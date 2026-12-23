# The Pixel 10's GPS: which chip, what is written, and what is in the way

The Pixel 10 (`frankel`, Tensor G5) has a Samsung System LSI GNSS receiver, called **KEPLER** or **K042**, silicon **S5540**, on an
SPI bus of the main CPU. It works its position out itself: no closed library is needed for that. But it has **no firmware of its
own, and the phone hands it over through the modem**. The modem's driver does that with `s5400=7` ([pixel10-modem.md](pixel10-modem.md)):
**without the modem running there is no position on this phone**. The rest, between that point and iOS's Location Services, is here:
the wire, the protocol, the daemon. **None of it has been run on a Pixel 10.**

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| The chip | Samsung S5540, "KEPLER", type K042 | the stock device tree (`gnssif`, `compatible = "samsung,exynos-gnss"`, `device,name = "KEPLER"`); `/vendor/etc/gnss/gps.cfg` (`gnss_device_type=K042`); the version string in `/vendor/firmware/kepler.bin` (`K42_S5540_PVT_4.15.5…`) | certain |
| Its bus | SPI bus 6, `0x3bf63000`, 3.125 MHz, words of 32 bits | the stock tree (`gnss@0`, `"samsung,gnss-spi"`, `spi-max-frequency`); word size: Google's published driver | certain |
| The bus's pads, clocks, reset | pads 50 to 53 of `lsios`; clocks 0x11 (SPI, 200 MHz) and 0x0a (registers), reset 0x1b, all of LSIO_S | the stock tree and Google's published pin table | certain |
| The chip's line to the phone | pad 0x14 of `cpm` (`GNSS2AP_HOST_REQ`), high: it has bytes, or it answers | the stock tree; the name from Google's published tree for this board | certain |
| The phone's line to the chip | pad 0x12 of `lsioe` (`AP2GNSS_MCU_REQ`), high: wake up and listen | the same | certain |
| An interrupt of its own | none: the chip's line is the interrupt | the stock tree | certain |
| Its reset | not the main CPU's: no node in the tree names one | the stock tree | certain that it is not named; that it is the modem's is inferred |
| Its supplies | `L9S_GNSS_CORE` (LDO9S) and `L12S_GNSS_VDDIO` (LDO12S), "monitor only" for Android | the stock tree. No GNSS node refers to them, so nothing in Android's kernel switches them | certain as names |
| Who loads the firmware | Android's `gnssd` gives `kepler.bin` (1 088 232 bytes) to the modem's kernel driver, which puts it in memory shared with the S5400 modem; the modem loads and starts the chip over a link of its own | Google's published modem driver (`IOCTL_LOAD_GNSS_IMAGE`, channel `gnss_boot`, region `GNSS_FW`), the stock tree's memory map | strong |
| What runs over the wire | CHPP (Android's protocol for hubs of sensors) carrying one service, and in it SiRF's "One Socket" messages | `gps.cfg` (`chpp_present=1`, `chpp_betp_client=1`) and the phone's own `gnssd`, read for facts | strong, not seen on a wire |
| Who computes the position | the chip. Its navigation message has latitude, longitude, height, speed and its own estimate of the error | the same program's reading of that message | strong |
| What `gnssd` does then | configuration, assistance data from the network, NMEA for apps | the same | strong |

Read from Google's factory image CP4A.261205.008.B3 and the published kernel (`google-modules/soc/gs`, `private/devices/google`,
GPL-2.0). The GNSS is **not** behind the AoC: that has lines of its own to the chip, which the SPI path does not use.

## How the chip gets its firmware: the modem

The chip sits behind the modem, which holds its reset and has a link of its own to it. `s5400=7 s5400_power=1` (drivers/modem/s5400/hakios.s5400_gnss.c;
needs everything the modem needs, [pixel10-modem.md](pixel10-modem.md)):

1. the modem runs, its radio off;
2. `kepler.bin`, read from the phone's own `/vendor` at run time, is copied to `0xeac00000`: the last 4 MB of the 12 at `0xea400000` that the phone and
   the modem share;
3. on the modem's channel `0xf0`, messages of 14 bytes, each answered: how often the chip was started; does it run already (then nothing is loaded);
   its power, its reset held and let go; the image's address and size; run; and its word `0x60000001` that it does.

After that the chip talks for itself, over SPI. The daemon needs no change: until then it finds the chip asleep, says so and tries again every 30 s.
The messages were read from the phone's own `gnssd` by a separate reader; Android changes some of the chip's settings afterwards, which is left out.

No other way in was found: over SPI, Google's driver only ever talks to a chip that is already running.

## What is written

| File | What |
|---|---|
| [`drivers/gnss/kepler/hakios.lga_gnss.c`](../drivers/gnss/kepler/hakios.lga_gnss.c) | the kernel's half: where the chip is on this phone, and `/dev/hakios-kepler`, a pipe of bytes for root |
| `drivers/gnss/kepler/hakios.kepler_link.h` | what goes over the wire and when: the two lines, both directions, the order of the bytes |
| `drivers/soc/lga/spi/hakios.lga_spi.c` | SPI bus 6 beside the ones it had |
| `tools/ios27/gnss/kepler/chpp.c`, `betp.c`, `osp.c`, `session.c` | the protocol, a layer each: packets that arrive, the chip's service and its messages, the position in them, the conversation |
| `tools/ios27/gnss/scion-gnssd.c`, `receiver.h`, `receiver_loop.c` | the daemon that is Location Services' GNSS on iOS 27, and the loop that drives a receiver, the same for both phones |
| `tools/ios27/gnss/receiver_s9.c`, `receiver_kepler.c` | a back end each: the S9's, and the Pixel 10's |

The daemon takes the back end whose device the phone has. The S9's half was moved, not changed: the calls it makes to its chip, their
order and its log lines were compared with those of the loop before the split, through failures, restarts and a lost device, and
are the same.

There are two GNSS daemons in this repository. `userland/src/gnssd.m` is the one of the S9's iOS 16.5; the Pixel runs iOS 27, whose
daemon is `scion-gnssd`, so that is the one that was split. `gnssd.m` is as it was.

### The device

`/dev/hakios-kepler`, root only, one program at a time. `read()` gives the chip's bytes in order, `write()` sends one message of up to
4096. A write to a chip that does not answer ends after 5 s with `ETIMEDOUT`. There is nothing to configure: whoever opens it speaks
the chip's protocol.

### Positions are real or there are none

- A message that says it is no fix, one from dead reckoning, and one with fewer than three satellites give nothing.
- The time comes from the message too: the date, the leap seconds and the week's clock in it have to agree within a second.
- The error is the chip's own estimate. Without one there is no fix; without one for the height there is no height.
- Nothing is remembered from the last fix, and there is no fallback of any kind.
- `scion-gnssd -T`, made-up fixes in the open sea, is a test of Location Services that has to be asked for on the command line; it
  was there before and is the same.
- The kernel's log has counts of bytes. The daemon's has states and counts. Neither ever has a position or a time of day.

## The arguments

| Argument | What |
|---|---|
| `lga_gnss=0` | nothing at all |
| `lga_gnss=1` | a look, once: are the two supplies on, how are the two lines. Nothing is switched |
| `lga_gnss=2` | the device. The default. **Nothing is touched until something opens it** |

All need `lga_cpm=3 lga_gpio=2 lga_spi=3`. Opening the device powers the subsystem of the phone's line and of the bus through the CPM,
drives one pad low, lets one in and sets the bus up. **No supply is switched**: when the PMIC says one of the two is off, opening it
ends there with `ENXIO`.

## The first run

One image, now, without the modem: `lga_cpm=3 lga_gpio=2 lga_gnss=1`. The log should say whether both supplies are on after the boot
loader, and that the chip's line is low. That is the one thing about this chip the phone can answer today.

With the modem's part there, and `scion-gnssd` in the root, in this order: the daemon's log says `the chip's positioning service
is open`; then `receiver: searching`; under the sky, within minutes, a rising number of fixes in its line of counts.

`scion-gnssd` gets into a root by the S9's step `98-gnss`, which the Pixel's list leaves out, since it would bring nothing yet:
`ENABLE_GNSS_PROVIDER` and that step have to be made to work without the S9's engine software when the modem's part is there.

## Tested, and what that does not show

On a computer, with sanitizers, every planted mistake caught:

| Test | What |
|---|---|
| `tools/kepler-link-test.sh` | the wire against a made-up chip: both directions, the order of the bytes, a chip that never answers, a bus that reads nothing |
| `tools/ios27/gnss/kepler-test.sh` | the protocol against a made-up chip that loses, spoils and repeats packets and starts over; every navigation message that is not a fix |
| `tools/ios27/gnss/receiver-test.sh` | the daemon's loop with both back ends: the S9's calls in their order, the Pixel's from a sleeping chip to fixes and back |

The driver and the two it uses (`lga_spi`, `lga_gpio`) compile with a Pixel 10 kernel's own compile line and Xcode 16.4, each file by itself:
no whole kernel was linked with them. `scion-gnssd` builds and links for iOS with `tools/ios27/gnss/build.sh`; it was not run.

The made-up chips were written from the same descriptions as the code. **What both have wrong, no test here can show.**

## What only a phone can answer

- Are both supplies on after the boot loader, or only once the modem runs?
- Does the chip take a CHPP reset as this side sends it, and offer its service under the same name?
- Does it search with nothing but the two requests this side makes? Android sends a long configuration first (its message 178,71); what of it is
  needed for a first fix is not known.
- Which status and measurement messages does it send when all are asked for (the masks in the request are our choice: all)?
- Are the fields of the navigation message where they were read to be? A wrong one shows as a clock that does not agree, and as no fix.
- How long to a first fix without assistance data: with a cold chip, minutes under open sky.
- Is a chip's line looked at every 10 ms soon enough, and what does it cost the battery?

## Not done

- **Assistance data.** What iOS offers (its time, a rough position, orbits) is acknowledged and not given to the chip, as on the S9.
- **Raw measurements and carrier phase**; satellites' places in the sky.
- **The chip asleep** while the phone sleeps, and geofences on the chip.
- **An interrupt** for the chip's line: looked at from a thread, only while the device is open.

## Sources

The stock device tree, `gps.cfg` and `gnssd` of the factory image, and Google's published kernel (GPL-2.0) were read for facts; none of
their code or files is here. CHPP is described and implemented in AOSP (`system/chre`, Apache-2.0); this is an implementation of
our own. What the fields of the navigation and satellite messages mean is documented by gpsd's SiRF driver (BSD-2-Clause).
[`NOTICE`](../NOTICE) has the credits.
