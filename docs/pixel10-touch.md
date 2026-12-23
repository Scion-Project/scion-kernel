# The Pixel 10's touch screen

State: written and tested on a computer, **not run on a phone**. The chip is a FocalTech FT3683U on SPI bus 20. The driver
only reads it; it does not switch its power, reset it, or write to it.

| | where | source |
|---|---|---|
| Chip | "focaltech,ts" on the SPI bus of 0x0db33000 (bus 20), panel 1080 by 2424, 10 fingers | stock device tree |
| Clock, out, in | aoc pads 71, 72, 73 on function 5 | stock device tree; function numbers from Google's pin table |
| Select | aoc pad 74 as a plain pad (function 0), low | the same |
| Interrupt | aoc pad 65, one of the pads the AoC shares with the main CPU | stock device tree |
| Reset | pad 17 of the PMIC, low is reset | stock device tree |
| Supplies | LDO26S (3.3 V, analog) and LDO27S (1.8 V, I/O) of the PMIC | stock device tree |

Facts from Google's drivers are read from the GPL-2.0 modules GrapheneOS mirrors (`kernel_pixel_6.12` at 5940a3171fc6:
`touch/focaltech/ft3683u`, `touch/common/touch_bus_negotiator.c`, `soc/rdo`). No code is copied. NOTICE names what the
Pixel 10 Pro port found first.

## Trying it

`lga_cpm=3 lga_gpio=2 lga_spi=3` and one of:

| | |
|---|---|
| `lga_touch=1` | a look: the supplies and the reset as the PMIC has them, then the chip's ID, firmware version and mode |
| `lga_touch=2` | then a read every 4 ms; the first 100 changes (`lga_touch_trace=N`) and a line a minute go to the log |
| `lga_touch=3` | and the fingers go to iOS: on iOS 27 through the kernel's own HID service (`sweet_hid_touch()`), on iOS 16.5 through `/dev/hakios-touch` |

The iOS 16.5 kernel needs `CONFIG_HAKIOS_LGA_TOUCH=y` (scion-frankel has it); the iOS 27 one has the driver for FRANKEL. Without `lga_touch=` nothing is touched.

What step 1 can say, and what it means:

| The log | Then |
|---|---|
| `LDO26S (3.3 V) is off`, or LDO27S | the boot loader leaves the chip without power. The driver stops before it drives any pad. Going on takes a PMIC write: the owner's decision |
| `its reset ... is driven, low` | the chip is held in reset; the same |
| `ID 5672` | it answers: go on to `lga_touch=2` |
| `ID 0000`, `did not take the read`, `does not match its checksum` | nobody drives the line. Pads, power, or the AoC has the bus |
| `answers without an ID` | the chip has power and its firmware is not running. Only its boot loader could help, which this driver cannot reach |

## Who has the bus

The bus is wired to both the main CPU and the always-on core (AoC), and only one may drive it.

- **At the start it is the main CPU's.** Google's kernel marks itself the owner when the touch driver registers, without
  asking the AoC. It hands the bus over when the screen goes off and asks for it back when the screen comes on, or after
  the AoC restarted, by messages to a service on the AoC (at most 500 ms for an answer).
- **In this kernel nothing runs on the AoC unless `lga_aoc=4` or `5` starts it** ([pixel10-aoc.md](pixel10-aoc.md)), so nobody can take the
  bus and nobody could answer. The driver switches the serial block and the three pads to SPI and uses them.
- **With the AoC's firmware running** (`lga_aoc=5`) the driver asks for the bus each time the firmware comes up and each time it says it
  was reset (`drivers/input/touch/hakios.lga_touch_bus.c`): eight bytes, an answer within 500 ms, three tries. It never gives the bus away, so
  the AoC never reads the touch screen here.
- **The pads decide, not the answer.** A pad's function lets one side drive it and not the other. The driver looks at the data pad's function every
  256 reads and after every failed read. On SPI's, it reads, whatever the AoC said. On another one, all fingers are lifted, nothing is
  sent, and the AoC is asked every 500 ms; the pads are put back on SPI only after it said yes.

`tools/lga-touch-test.sh` plays all of this against a made-up core: 16 scenarios, and 30 mistakes each caught. In the log:

| It says | It means |
|---|---|
| `the bus is the main CPU's` | asked and given |
| `the bus is the main CPU's by its pads, though ...` | refused, or no answer; touch works on |
| `the data pad is not on SPI: every finger lifted ...` | the AoC has the bus. Said once; asked twice a second until it gives it |
| `the bus is not shared: ...` | the AoC is not started by this kernel, so there is nobody to ask |

## Why it is polled

The interrupt can be read by the main CPU only while its pad is on the function that shares it with the CPM, and how long
the chip holds it, or whether it pulses at all, is a setting of its firmware that these sources do not give. A missed pulse is a missed finger, so
the report is read every 4 ms (32 ms with the screen dark, `touch_dark_poll=`). A read is 97 bytes, about 0.16 ms at 5 MHz.
`lga_touch=2` counts how often the interrupt is low, which will tell whether it can be used.

Polling means the same report can be read twice, or one missed. The rules, in `hakios.ft3683u_touch.h`: a report the same as
the last changes nothing; a finger missing from a report that has others has lifted; empty reports lift the fingers only
after 150 ms, because whether the chip sends empty ones while a finger rests is not known; a report that makes no sense is
dropped whole. After 25 failed reads in a row every finger is lifted and the chip is asked twice a second.

## What is never done

- No write to the chip: no function for one exists, so its settings, firmware and flash are out of reach.
- No supply switched and no reset pulsed. Google's driver does both at its start, and also sets the chip's heat map and
  touch features. If the chip needs its reset, that is a PMIC write to be decided on first.
- No PMIC command except three questions (is a supply on, a pad's direction, a pad's level): `hakios.cpm_pmic.h`.

## Files

| | |
|---|---|
| `drivers/input/touch/hakios.lga_touch.c` | where the chip is, the steps, the reading thread |
| `drivers/input/touch/hakios.ft3683u.h` | a read with its checksum, the chip's ID and versions |
| `drivers/input/touch/hakios.ft3683u_touch.h` | reports made into fingers down, moved and up; the scale to the panel |
| `drivers/input/touch/hakios.touch_post.h`, `hakios.poll_thread.h` | one way to iOS for both kernel trees; the polling thread's priority |
| `drivers/soc/lga/cpm/hakios.cpm_pmic.h` | the three questions to the PMIC |
| `drivers/soc/lga/spi/hakios.lga_spi.c` | bus 20 beside buses 15 and 18 |
| `tools/ft3683u-test.sh`, `tools/lga-cpm-test.sh`, `tools/lga-pcie-test.sh` | the tests, each with planted mistakes |

## Not known until a phone run

1. Whether the boot loader leaves both supplies on and the reset high.
2. Whether the CPM lets this kernel ask about the PMIC (Google's kernel asks the same questions). If it will not answer, the
   driver logs that and goes on: it opens the bus without knowing that the chip has power.
3. Whether the chip reports in format 2 (sixteenths of a pixel; Android makes tenths of them) without being told to; format 0 is read too, and that it
   counts in panel pixels is a guess.
4. Whether X and Y run the way the picture does. On iOS 27, Scion-Project/xnu#197 gives the HID service this panel's height;
   without it a finger lands 12 pixels low.
5. Whether 5 MHz works without the 25 ns sample delay the stock device tree gives for 20 MHz.
6. Whether empty reports come while a finger rests.
