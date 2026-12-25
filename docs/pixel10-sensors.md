# The Pixel 10's sensors: which chips, whose they are, and the driver

The Pixel 10 (`frankel`, Tensor G5) has an accelerometer with a gyroscope, a magnetometer, a barometer, a light and proximity sensor under the
display and a second light sensor at the back. In Android they belong to the **always-on core (AoC)**, a processor of its own whose firmware
reads them and sends samples to Android. **Here the main CPU reads the chips itself**, over the same pads, while the AoC does not run.
The driver is written and tested on a computer. **None of it has been run on a Pixel 10.**

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| Accelerometer and gyroscope | TDK ICM-45631, I2C address 0x68, pads 35 (clock) and 36 (data) of the AoC's pin controller | the phone's sensor settings¹; pads by their names in the stock device tree (`AOC_SNS_I3C4_…`); answered with its ID, 0xe8, on a Pixel 10 Pro² | strong |
| Magnetometer | MEMSIC MMC5616WA, 0x30, pads 67 and 68 (a 1.2 V pair) | the same; MEMSIC's data sheet, version 1.7 | strong |
| Barometer | Goermicro SPL07-003, 0x77, pads 33 and 34 | the same; Goermicro's data sheet, version 1.0 | strong |
| Light and proximity | ams OSRAM TMD3743, 0x39, pads 33 and 34 | the same. No public data sheet: registers read from the phone's own sensor firmware¹ | strong for the address, medium for the registers |
| Rear light | ST VD6282, 0x20, pads 33 and 34 | the phone's sensor settings¹ | strong; only asked for its ID |
| Bus of all of them | takes plain I2C at 400 kHz. Android uses I3C for the first two | the phone's sensor settings¹; plain I2C was used on a Pixel 10 Pro² | strong |
| Their supplies | LDO7S, 1.8 V, then LDO5S, 3.3 V, of the second power chip | the stock device tree (`sensor_1v8-supply`, `sensor_3v3-supply` of the AoC's node) | certain |
| Those two after the boot loader | off | logs of a Pixel 10 Pro² | not known for this phone |
| Pads after the boot loader | plain ones (function 0), nobody drives them | the same² | not known for this phone |
| A serial block of the main CPU on those pads | none | the stock device tree and Google's published pin table: only the AoC's blocks | strong |
| Interrupt lines | pads 55 (IMU), 85 (barometer), 86 (light, proximity); none for the magnetometer | the phone's sensor settings¹ | strong; not used here |
| How the chips sit | below | the phone's sensor settings¹ | strong; the sign convention is to be checked on the phone |

¹ Facts that exist only in closed files, **read from the phone's own files by a separate reader**, who described them in his own words; the driver was
written from that description, not from the files: the sensor registry `/vendor/etc/sensors/registry/frankel_common.reg` and `frankel_dvt.reg` (parts,
buses, axes, thresholds, the light's weights), the AoC's firmware `/vendor/firmware/aoc.bin` (the TMD3743's registers and order, the ICM-45631's
reset and filter settings) and `sensors.usf.so` (the display's own light). Factory image CP4A.261205.008.B3.
² Anders Madsen's Pixel 10 Pro port (MIT), its logs and notes. That is another phone of the same family with the same parts.

## Two ways to the sensors, and the one taken

**(a) Through the AoC.** Its firmware (24.8 MB, signed by Google) is loaded and started, then its sensor service is asked over the mailbox. That
is Android's way and the one that uses least power. It needs: the loader and the security processor's check of the image, the supplies, the
service's messages, and the sensors' settings and calibration that Android's side hands to it at every start. None of that runs here yet
([pixel10-audio.md](pixel10-audio.md) has the loader's state).

**(b) Straight from the main CPU.** While the AoC does not run, its pads are plain pads that the main CPU can move, so the chips are read over
I2C made in software, wire by wire. It needs two supplies turned on and nothing else.

**(b) is taken**: every part of it but the light sensor was seen to work on the Pixel 10 Pro, it loads no firmware, and it fails harmlessly: a chip that does not answer.
Its price is CPU time. One read of the accelerometer is a third of a millisecond; with everything on, below a twentieth of one core on the
made-up phone of the tests.

### Together with sound

Sound needs the AoC (`lga_aoc=4` and up), and **the AoC's firmware takes the sensors' pads** when it starts. So:

- `lga_sensors=` and `lga_aoc=4` are not for the same boot. Both read the same chips, and neither would know of the other.
- If it happens, this driver gives way: before it moves a wire it looks whether both pads are still plain ones. If one is not, it stops for good, writes
  nothing any more and says so (`somebody else has the sensors' wires`). Between that look and the next lies one bit: at most three writes to a pad that has
  just changed hands. A pad's own level counts only while it is a plain one, so the wire should not see them.
- When the AoC runs for sound, the samples have to come from it: a second source beside this one, behind the same interface
  (`struct hakios_sensor_source`). Everything from the sample to iOS stays. What is missing for it is a client of its sensor
  service. There is an open one to learn from: omamobile's sensor package (MIT, `packages/omamobile-sensors` in github.com/omamobile/omamobile) speaks to the same
  service on the Pixel 7 Pro, where its authors report motion, light, proximity and compass with the phone in daily use. It has the messages (FlatBuffers), the order,
  and two things to mind: Android's registry has to be loaded into the AoC first, and the AoC has to be told the display's state and refresh rate, or
  the sensor under the display gives nothing. Whether the Pixel 10's firmware takes the same messages has not been tried.
- The two supplies are the same ones the AoC's load needs, and are turned on by the same function (`hakios_lga_cpm_sensor_rails_on()`).

## What is written

| File | What |
|---|---|
| [`drivers/input/sensors/hakios.sensor_feed.c`](../drivers/input/sensors/hakios.sensor_feed.c) | from a sample to iOS, for every phone: the HID services and `/dev/hakios-sensors`. Taken out of the Galaxy S9's hub driver, which uses it now |
| `drivers/input/sensors/hakios.sensor_poll.h` | which chips measure, when each is read, what happens when one does not answer, the turn to the phone's axes |
| `drivers/input/sensors/hakios.sensor_text.h` | a sample as a line of the log |
| `drivers/input/sensors/chips/hakios.sensor_chip.h` | the one interface of a chip: who it is, start, read, stop |
| `drivers/input/sensors/chips/hakios.icm45631.h`, `mmc5616.h`, `spl07.h`, `tmd3743.h` | the chips, with nothing about a phone in them |
| `drivers/input/sensors/lga/hakios.lga_sensor_wires.c` | the Pixel's three pairs of pads as buses |
| `drivers/input/sensors/lga/hakios.lga_sensors.c` | what is on this phone, the arguments, the steps, the thread |
| `drivers/soc/i2c/hakios.soft_i2c.h` | I2C made in software, for any phone |
| `drivers/soc/lga/cpm/hakios.cpm_rail_on.h` | the two supplies (and the USB repeater's two) |

### Samples

The units are the S9's, so nothing behind the driver changes (`sys/hakios.sensors.h`): the accelerometer at 8 g, the gyroscope at 1000 degrees a
second, the field in steps of 15 nT, the pressure in 1/4096 hPa, light in lux, proximity near or far.

| Sensor | Read every | What the chip does between |
|---|---|---|
| accelerometer, gyroscope | 50 ms (`lga_sensors_ms=`) | measures by itself, 100 times a second |
| magnetometer | 100 ms | sleeps; each measurement is asked for |
| barometer | 1 s | measures 4 times a second, 74 ms of work |
| light | 200 ms | one measurement, 25 ms |
| proximity | 100 ms | one measurement, two pulses of infrared light |

**Only what somebody takes is measured.** Without `/dev/hakios-sensors` open and without a HID service that asked, no chip runs and no wire moves; the
driver looks twice a second whether that changed. With only the rotation's program there, the accelerometer runs and nothing else. A program can set a sensor's rate, as on the S9.
A chip that fails is left alone for half a second, then twice as long each time up to 32 s; the others go on.

**No interrupt and no FIFO.** The chips' lines go to the AoC's pin controller, and whether its interrupts can reach the main CPU is not known. The FIFO would save
wake-ups only for programs that accept late samples, which iOS's rotation does not. Both can come later behind the same interface.

### How the chips sit

For each axis of the phone (x right, y up, z out of the screen), the chip's axis that points that way:

| Chip | Pixel 10 | Pixel 10 Pro, for comparison | Argument |
|---|---|---|---|
| ICM-45631 | `2,-1,3` | `1,2,3` | `lga_sensors_axes=` |
| MMC5616WA | `-2,-1,-3` | `-2,-1,-3` | `lga_sensors_mag_axes=` |

Anything that is not one of the 24 ways a chip can sit is refused, and the usual one stays. `lga_sensors=2` shows whether it is right: flat on a table,
screen up, `0 0 1000 mg`; upright, `0 1000 0`; on its left side (right edge up), `1000 0 0`.

## Light

The light sensor looks through the display, so it sees the picture above it too.

- **By itself** (the usual way here) one measurement takes 25 ms, six of the display's 240 pulses a second. The light of the pixels above it is in the
  result. How much that is nobody has measured without Android: **a question for the phone**, and until it is answered the brightness that iOS sets from
  it may be too high with a white picture.
- **In step with the display** (`lga_sensors_vsync=1`), as Android does it: one sample of 1.6 ms, 3266 µs after a picture's start, falls into the dark part between two
  pulses. What is left of a white picture is then below 1 lux up to a brightness of 791 of 4095, and about 7 lux at 3499 (worked out from
  Android's own numbers). Above 791 the dark part is shorter than the sample; Android goes down to 0.3 ms there, this driver does not yet. It needs the display's
  line to the chip, and the picture 60 times a second; whether that line carries anything here is the other question.
- Android then also takes off what is left, from the mean colour above the sensor and the brightness. **Not done here**: with the display in step it is a lux or
  less where it matters, in the dark, and the driver does not see the picture.
- Lux is a weighted sum of the five colours the chip counts, except for light whose clear-to-green ratio is far from a lamp's or the sun's: there the wide channel alone.

The rear light sensor is only asked who it is (step 1). iOS has no use for a second one.

Proximity: near from 1500 above the baseline, far again at 900. The baseline is a typical one (6102); a phone whose own is lower corrects it after eight
readings below zero. One whose own is higher reads as near too early: step 2 shows that (`far, 0` with nothing in front is right).

## The arguments

| Argument | What |
|---|---|
| `lga_sensors=1` | a look: the AoC's state, the two supplies, each pad, and who answers. Nothing is set up in any chip |
| `lga_sensors=2` | then every chip measures, and one sample of a kind a second goes to the log (120 lines, `lga_sensors_trace=N`) |
| `lga_sensors=3` | and to iOS: `/dev/hakios-sensors` and the HID services that `shub_hid=N` names ([SENSORS.md](ios27/SENSORS.md)) |
| `lga_sensors_power=1` | **may turn on the two supplies.** Without it a phone whose sensors have no power is left so |
| `lga_sensors_chips=N` | which: 1 the IMU, 2 the magnetometer, 4 the barometer, 8 light and proximity, 16 the rear light sensor. All without it |
| `lga_sensors_ms=N` | how often the IMU is read (50) |
| `lga_sensors_axes=`, `lga_sensors_mag_axes=` | how the chips sit |
| `lga_sensors_vsync=1` | light and proximity in step with the display |

All need `lga_cpm=3 lga_gpio=2`. Without `lga_sensors=` nothing is touched.

### What is written to the phone's hardware

- **The two supplies**, only with `lga_sensors_power=1`, and only those two: the code has no way to name another one, so no camera supply either. It turns on and never sets
  a voltage. Each has to be set to its stock voltage already, or nothing is written; one that is on is left alone; both stay on until the phone is switched off.
  Which supply a number means was in doubt: the phone's boot loader counts the second power chip's supplies three higher than Google's kernel does, and in its count our two
  numbers would be `L4S_SPARE` and `L2S_CSI`, a camera's. The kernel's count is the right one on the Pixel 10 Pro: asked with these numbers, the power processor gave the voltage steps
  of 1.8 V and 3.3 V, and turned on they woke the motion chip². And should it be otherwise here, nothing is written: both are read before either is
  turned on, and `L2S_CSI` cannot be set to 3.3 V (its range in the stock device tree ends at 1.4 V).
- **Six pads**, only while they are plain ones: pulled up, and pulled low or let go, never driven high. At the end they are left as they were found.
- **The chips' registers** from step 2 on. Nothing in any chip that outlasts its power is written.

## The first run

1. `lga_cpm=3 lga_gpio=2 lga_sensors=1 lga_sensors_chips=3`: the supplies are read, nothing is turned on. If they are off the log says so and it ends there.
   It also ends there, before any pad is read, if the CPM does not call the always-on core's part of the chip on (state 2 or 3): the log has the number.
2. The same with `lga_sensors_power=1`. Expected: `both supplies turned on`, then `ICM-45631 … ID 0xe8, there` and `MMC5616WA … ID 0x11, there`.
3. Without `lga_sensors_chips=`: the barometer, the light sensor and the rear one too (pad 34 is on the stock tree's list of pads the main CPU's
   kernel leaves alone; the Pixel 10 Pro's port moves it with no harm seen, but let the other two pairs show first that the way works).
4. `lga_sensors=2`: the phone flat, upright, on its side; a hand over the sensor; a dark room with a white and a black picture; and the same with `lga_sensors_vsync=1`.
5. `lga_sensors=3 shub_hid=0x13`: rotation, motion and light in iOS; then `0x33` with proximity, then `0xf3`.

| The log | Then |
|---|---|
| `the sensors have no power, and lga_sensors_power=1 is not there` | as expected after a cold start: step 2 |
| `no chip answers at this address` for all on one pair | the pair's pads or its level. The line before it has each pad's function, pull and level |
| `a pad has another function than the plain one` | the AoC, or the boot loader for it, has the pad. Nothing was written |
| `another part than this kernel knows` | a second source of the part; the ID is in the line |
| `the clock wire does not rise`, `the data wire stays low` | no pull, no power, or a chip without power that holds its pair down |

## Tested, and what that does not show

On a computer, with sanitizers, every planted mistake caught:

| Test | What | Mistakes |
|---|---|---|
| `tools/soft-i2c-test.sh` | the I2C master against a chip that sees two wires, with a rule for each of I2C's times | 14 |
| `tools/sensor-chips-test.sh` | each chip's file against a model of that chip on its wires: from the first register to a sample in its unit, wrong IDs, frozen and dead chips, both ways of measuring light | 58 |
| `tools/lga-sensors-test.sh` | the whole driver on a made-up phone, a new boot for each of 17 cases: no power without leave, only the chips named, only what somebody takes, a chip that goes and comes back, the AoC taking the pads | 37 |
| `tools/sensor-feed-test.sh` | the way to iOS, with the S9's hub driver as the source: what it logs and hands on, compared to the letter with what it did before the split | 22 |
| `tools/lga-cpm-test.sh`, `tools/lga-pcie-test.sh` | the supplies; the pads as open drain with a pull | 35, 44 |

The driver and what it uses compile for the Pixel's iOS 27 kernel, file by file (`tools/ios27/ksyntax.py`).

The models were written from the same data sheets and descriptions as the driver. **What both have wrong, no test here can show.** That is most
likely for the TMD3743, which has no public data sheet.

## What only a phone can answer

| Question | Answered by |
|---|---|
| Are the two supplies off after this phone's boot loader, and set to 1.8 V and 3.3 V? | `lga_sensors=1`, its line about the supplies |
| Are all six pads plain ones, and do their own pull-ups lift the wires fast enough? | step 1, a line for each pad, and whether the chips answer |
| Do all five chips answer, with these IDs? | step 1 |
| Do the axes and their signs hold? | step 2, the three positions above |
| Does gravity read 1000 mg, and is 0 the gyroscope's reading at rest? | step 2. Per-phone calibration is not applied (below) |
| What does the display add to the light, by itself? | step 2 in the dark, white against black |
| Does the display's line reach the light sensor without Android? | `lga_sensors=2 lga_sensors_vsync=1`: `no result` in the log means no |
| This phone's proximity baseline | step 2: the number beside `far` with nothing in front |
| What the polling costs the battery | the gauge, an hour with `lga_sensors=3` against one without |

## Not done

- **Calibration.** Each phone has its own matrices in its persist partition. Android's default ones are near the identity (below 1 % for the IMU, 10 % between two of
  the magnetometer's axes); in which frame they apply is not known, so none is applied.
- **The proximity sensor when nobody asks.** With `shub_hid=0x20` its infrared light pulses ten times a second as long as the service exists. The fork's
  HID services say how often iOS wants each sensor (`hakios_sensors_hid_rates()`, in a tree that has `HAKIOS_SENSOR_HID_RATES`): the accelerometer,
  gyroscope, magnetometer and barometer then rest until asked and are read at the rate asked. Light and proximity are read before that too, because
  iOS is not known to ask for them that way. If a run with `shub_hid=0xfb` shows that it does (`is told "ReportInterval"`), they can rest too.
- **The display off.** The S9's driver learns that the screen is dark and slows down; the Pixel's display driver in the iOS 27 tree has no such question yet.
- **Sleep of the whole phone.** There is none yet on this phone. While the kernel's threads stand still no chip is read; the ones that were measuring go on by themselves.
- The display's own light taken off; samples of 0.3 ms above a brightness of 791; 120 pictures a second with `lga_sensors_vsync=1`.
- Interrupts, the FIFO, the rear light sensor, step counting and gestures (the AoC does those in Android).

## Sources

Public: MEMSIC's data sheet of the MMC5616WA (1.7), Goermicro's of the SPL07-003 (1.0), TDK's register headers of the ICM-45686 and ICM-45605 (BSD-3-Clause) and the
ICM-45631's product brief, ams's data sheet of the TMD3719 (an older part whose trigger register is the same), the phone's stock device tree, Google's
published kernel modules (GPL-2.0, facts only), Anders Madsen's Pixel 10 Pro port (MIT) and omamobile's sensor package (MIT, its description only). Closed, through the separate reader: the
three files named under the first table. No code, text or file of any of them is here. [`NOTICE`](../NOTICE) has the credits.
