# The Pixel 10's cameras

**Where it is: each of the four cameras can be powered up, asked who it is and powered down. There is no picture yet.** Written and
tested on a computer against a model of the chips; not run on a phone. The driver is `drivers/camera/lga/`; what every phone's
camera shares is in [camera-core.md](camera-core.md), and the flashlight is `drivers/camera/flash/`.

## What is there

| | main | ultra-wide | telephoto | front |
|---|---|---|---|---|
| Sensor | Samsung GN8 | Sony IMX712 | Samsung 3J1 | Samsung 3J1 |
| I2C bus, address | 1, 0x10 | 13, 0x1a | 3, 0x10 | 8, 0x10 |
| Its number | 0x08e8 at 0x0000 | 0x07, 0x12 at 0x0016 | 0x30a1 at 0x0000 | 0x30a1 at 0x0000 |
| Clock, 24.576 MHz | MCLK2, LSIO_S pad 1 | MCLK1, pad 0 | MCLK6, pad 5 | MCLK3, pad 2 |
| Reset | LSIO_S pad 13 | LSIO_E pad 10 | LSIO_S pad 21 | LSIO_E pad 6 |
| Its own supplies | LDO 1 (2.9 V), LDO 4 (2.9 V), pads 2 and 5 of the main power chip | LDO 2 (2.85 V), LDO 6 (1.2 V) | LDOs 3 (2.85 V), 4 (2.9 V), 5 (3.0 V), 7 (1.1 V) | switches 1 and 2 |

The LDOs and the two switches are those of an SLG51002 (I2C bus 7, 0x75), which the main power chip's pad 8 lets run. In front of it are an
RT6160 at 3.2 V (0x77, pad 9) and a 1.35 V converter (pad 15). LDO 22 of the second power-management chip, 1.85 V, feeds every sensor's
interface and the pull-ups of the four buses. The front and the telephoto camera share one CSI-2 port behind a switch (LSIO_S pad 10), so they
can never run together, and as the same sensor they give the same number.

**Sources.** The buses, pads, clocks, supplies, voltages, the order and the waits: the phone's own stock device tree (Google's factory
image CP3A.261005.005). The power chips' and the CPM's registers and messages: facts from Google's and Linux's GPL-2.0 drivers, no
code. The sensors' names, their numbers and where those are read: read from the phone's own camera library, by a separate reader who
wrote the facts down; nobody who wrote the driver has opened it.

## The arguments

| Argument | What |
|---|---|
| `lga_camera=1` | a look, reading only, through the power-management processor: the state of the two groups of serial blocks, the cameras' five pads and their interface supply |
| `lga_camera=2` | the supplies all cameras share switched on; the power chips' numbers and the limits the SLG51002 holds for each LDO; off again. No sensor has power |
| `lga_camera=3` | ... then one camera powered up, its number read, powered down: `lga_cam=0` main, `1` ultra-wide (the default), `2` telephoto, `3` front |
| `lga_camera=4` | ... all four, one after another |
| **`lga_cam_power=1`** | **allows the camera's supplies to be switched**: five pads of the main power chip, one supply of the second at 1.85 V, the four sensor clocks. Steps 2 to 4 stop without it |

All need `lga_cpm=3`; from step 2 on also `lga_gpio=2 lga_i2c=3`. The kernel needs `CONFIG_HAKIOS_LGA_CAMERA=y` where its configuration chooses
the drivers; iOS 27's kernel for this phone always has it.

## The first runs, one image each

**From run 2 on these switch supplies nobody has switched from this kernel before: only with the phone's owner there and agreeing.** Go on only
when the run before said what it should.

| Run | What the log should say | What it tells, if not |
|---|---|---|
| **1** `lga_cpm=3 lga_camera=1` | five pads, each `driven, low` (or `an input`); `the interface supply is off` | a pad that is high or a supply that is on: something of the boot loader's uses it. Stop, and send the log |
| **2** `lga_cpm=3 lga_gpio=2 lga_i2c=3 lga_cam_power=1 lga_camera=2` | `the power chip's number is b13103, the converter's` a number that starts with `a`; seven LDOs, each `wanted` value between its two limits | `the CPM does not allow this kernel that of the PMIC`: this way is closed. `not numbered as this kernel numbers them`: LDO 22 has another number, and nothing was written. `afda01`: the early revision, which this driver leaves alone. A wanted voltage outside the limits: the tree and the chip disagree, and that camera is not to be powered |
| **3** the same with `lga_camera=3` | `ultra-wide (Sony IMX712), bus 13 at 1a: number 712, expected 712: it is there` | `a line of the bus is low`: the interface supply or the pads' settings. `a camera supply did not come up`: that LDO. No answer with all of that good: the clock's pad (below) |
| **4** the same with `lga_camera=4` | the same line for all four, and `step 4 is over` | which camera, and at which step it stopped |

`NOT EVERYTHING WENT OFF`, or `powering down:` followed by a reason, in any run: switch the phone off, and do not go on.

## What it will not do

- **Give a supply another voltage.** Each has one, checked against the stock tree's in the code that writes it; the power chip's own limits are read
  first, and an LDO they do not allow stays off. A supply that is found on at another voltage is left alone.
- **Write any other register of the power chips**, or switch the SLG51002's LDO 8, which nothing on this phone is on.
- **Stay on after a failure.** Whatever fails, what is on goes off, in the stock order, and the run ends.
- **Touch the calibration memories or the lens chips.**

## What only a phone can answer

- Does the CPM let this kernel set the cameras' pads and LDO 22 of the second chip?
- Does the clock block drive a sensor's clock pad by itself? The stock tree also asks for the pad's own output enable, and for a drive strength;
  here the pad is only handed over.
- Do the 3J1 of the telephoto and the main sensor over plain I2C take the two words that start the front's? The stock phone runs the main one's bus as
  I3C; its tree keeps settings for I2C, and those are used here.

## What is next

Raw frames from one sensor into memory, the ultra-wide first (its tables are the shortest), then the other three; focus, exposure and white balance; and
iOS's four cameras over the shared core.
