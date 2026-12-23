# The Pixel 10's cameras

**Where it is: the four cameras can be powered up, asked who they are, their raw frames stored and described in the log, and given to iOS
through `/dev/hakios-camera`, one camera at a time. Three of them focus, with an argument of its own.** Written and tested on a computer against models of the chips; not run on a phone. The driver is `drivers/camera/lga/`; what every phone's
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

## From a sensor to memory

No firmware takes part. The front end of the picture path ("ISP FE", `0x0f000000`) holds the links' PHYs and hosts, a receiver, and a memory
writer for each of the receiver's streams; the processor writes all of its registers. Everything behind it (the picture processors Google's own
camera uses) stays off: iOS wants raw frames.

| | main | ultra-wide | telephoto | front |
|---|---|---|---|---|
| Picture, 30 a second, raw 10 | 4000 x 3000 | 4208 x 3120 | 3976 x 2736 | 3840 x 2736 |
| Link | 1: C-PHY, 3 trios, 2740 Msym/s | 4: D-PHY, 4 lanes, 1106 Mb/s | 6: D-PHY, 4 lanes, 1665 Mb/s | 6, the same port |
| Settings from the phone's `/vendor` | 5397, and 392 for its mode | none | 371 | 364 |

A sample takes 16 bits in memory. The long lists of settings are not in this repository: the driver finds them in the phone's own
`/vendor/apex/com.google.pixel.camera.hal.apex` by how they begin, and takes a list only if it also ends where it should
(`sensor/hakios.lga_cam_table.h`). The root has to be on the phone's own storage for that. The ultra-wide needs none.

**Sources.** The front end's place, power and SMMU: the stock device tree and Google's GPL-2.0 kernel (facts, no code). Its registers, the PHYs'
settings and the sensors' modes: read from the phone's own camera library by the same separate reader. The SMMU's registers: Arm's
published architecture. That the links are 1, 4 and 6 is the reader's inference from the ports' letters; the log says whether the lanes agree.

## From memory to iOS

With `lga_camera=8` the driver is the back end of the shared camera core ([camera-core.md](camera-core.md)), and iOS's capture stack reads
`/dev/hakios-camera` as on the Galaxy S9. It sets exposure and gain by what it sees, and does white balance and the picture itself.

- **Nothing is powered until something reads**, and two seconds after the last read everything is off again. Another camera asked for: the one that
  runs goes down first, then the other comes up. Only one ever has power.
- **A frame is a copy.** The receiver writes into three places of its own; each finished picture is made a frame in ordinary memory, so nothing a program
  does can meet the hardware's writes.
- **Half size, by default:** each sample the mean of four of its colour: 2000 x 1500 main, 2104 x 1560 ultra-wide, 1988 x 1368 telephoto, 1920 x 1368 front.
  That is what iOS's side works through in time on the S9 (2016 x 1512). `lga_cam_full=1` gives the whole pictures, up to 4032 x 3024, for a photograph's sake.
- **The colours' order is asked of the sensor.** No source here has it. A camera's first stream begins with the sensor's own flat colours for a moment; their
  places say which is which, and the log says so once per camera.
- **Focus is iOS's side's**, by contrast, as on the S9; with `lga_lens=2` the driver puts the lens where the search asks, between the two ends the module's
  factory measured. Without it the frames say that there is no lens to move. The ultra-wide has none.
- The black level is 64 of 1023, from the phone's own tuning files (by the separate reader). Shading at the corners is corrected only with `lga_cam_factory=2`.

## The arguments

| Argument | What |
|---|---|
| `lga_camera=1` | a look, reading only, through the power-management processor: the state of the two groups of serial blocks, the cameras' five pads and their interface supply |
| `lga_camera=2` | the supplies all cameras share switched on; the power chips' numbers and the limits the SLG51002 holds for each LDO; off again. No sensor has power |
| `lga_camera=3` | ... then one camera powered up, its number read, powered down: `lga_cam=0` main, `1` ultra-wide (the default), `2` telephoto, `3` front |
| `lga_camera=4` | ... all four, one after another |
| `lga_camera=5` | no camera and none of its supplies: the front end powered up through the power-management processor and reset; the state of its SMMU said; off again |
| `lga_camera=6` | ... and its own picture generator run, 4208 x 3120 in four flat colours, stored in memory and checked |
| `lga_camera=7` | one camera (`lga_cam=`) powered up, its number read, eight frames stored, the last one described, powered down |
| `lga_camera=8` | all four cameras behind `/dev/hakios-camera` |
| `lga_lens=1` | with any step that switches a camera on: its lens chip asked, the module's two end positions and where the lens is said. Nothing is told to move |
| `lga_lens=2` | ... and the lens driven: steps 3 and 4 send it to the closest and back, step 7 takes its frames at infinity, step 8 puts it where iOS's search wants it. The main camera's stabiliser holds its lens in the middle, without correcting |
| `lga_cam_full=1` | with step 8: whole pictures instead of half-size ones |
| `lga_cam_tele=N` | with step 8: how much closer the telephoto's picture is than the main camera's, in hundredths. Without it 447, from the makers' fields of view |
| `lga_cam_test=1` | with step 7: the sensor's own flat colours in place of what the lens sees. They tell the order of its colours: red `768`, the green on red's lines `512`, the other green `384`, blue `256` |
| `lga_cam_smmu=1` | with steps 5 to 7: if the front end's SMMU refuses everything after power-up, one bit of it is changed so that addresses pass. Without this argument such a run ends |
| `lga_cam_factory=1` | with any step that switches a camera on: what the factory measured of its module is read, once, and judged. The log says whether it is believable, and no number of it |
| `lga_cam_factory=2` | ... and given to iOS's camera program, which moves the white balance's lights to the module's own and corrects its shading |
| **`lga_cam_power=1`** | **allows the camera's supplies to be switched**: five pads of the main power chip, one supply of the second at 1.85 V, the four sensor clocks. Steps 2, 3, 4, 7 and 8 stop without it |

All need `lga_cpm=3`; steps 2, 3, 4, 7 and 8 also `lga_gpio=2 lga_i2c=3`. The kernel needs `CONFIG_HAKIOS_LGA_CAMERA=y` where its configuration chooses
the drivers; iOS 27's kernel for this phone always has it.

## The first runs, one image each

**Runs 2, 3, 4 and 7 to 13 switch supplies nobody has switched from this kernel before: only with the phone's owner there and agreeing.** Runs 5 and 6 touch
no camera, and do not depend on 2 to 4. Go on only when the run before said what it should.

| Run | What the log should say | What it tells, if not |
|---|---|---|
| **1** `lga_cpm=3 lga_camera=1` | five pads, each `driven, low` (or `an input`); `the interface supply is off` | a pad that is high or a supply that is on: something of the boot loader's uses it. Stop, and send the log |
| **2** `lga_cpm=3 lga_gpio=2 lga_i2c=3 lga_cam_power=1 lga_camera=2` | `the power chip's number is b13103, the converter's` a number that starts with `a`; seven LDOs, each `wanted` value between its two limits | `the CPM does not allow this kernel that of the PMIC`: this way is closed. `not numbered as this kernel numbers them`: LDO 22 has another number, and nothing was written. `afda01`: the early revision, which this driver leaves alone. A wanted voltage outside the limits: the tree and the chip disagree, and that camera is not to be powered |
| **3** the same with `lga_camera=3` | `ultra-wide (Sony IMX712), bus 13 at 1a: number 712, expected 712: it is there` | `a line of the bus is low`: the interface supply or the pads' settings. `a camera supply did not come up`: that LDO. No answer with all of that good: the clock's pad (below) |
| **4** the same with `lga_camera=4` | the same line for all four, and `step 4 is over` | which camera, and at which step it stopped |
| **5** `lga_cpm=3 lga_camera=5` | `the front end's SMMU lets addresses through`, `the front end is on and reset` | `the CPM ...`: its subsystem or a domain is not this kernel's to switch. A reset that does not finish: a clock is missing. `refuses everything`: repeat with `lga_cam_smmu=1` |
| **6** the same with `lga_camera=6` | `generated: 8 frames`, `0 lost`, both error words 0; which ten bits of a sample are used; whether its writes are seen through the caches; `the four colours asked for, in every line` | `no frame arrived`: the generator or the writer is set up wrongly, before any sensor is in question. `lines not written`: the writes do not reach memory |
| **7** run 3's arguments with `lga_camera=7` | `link 4: lanes at rest`, `8 frames`, four rows of least, most and mean, and a map of 8 x 6 patches that gets darker where a hand covers the lens | `NOT AT REST`: another link number, or the sensor does not drive its lanes. At rest but no frame: the PHYs' settings |
| **8** the same with `lga_cam_test=1` | four flat values | which of the four places is red: the order of the colours |
| **9** run 7 with `lga_cam=2`, `3`, then `0` | first `settings are at` a place in the package, then as run 7 | `are not in the phone's camera package`: Android's update moved or changed them; the log and its version are needed |
| **10** run 3's arguments with `lga_camera=8`, then the Camera app: the back camera, the front one, back again | `/dev/hakios-camera is there`; at the app's start `its flat colours are` four numbers and `order` 0 to 3; when it closes, how many frames and how many were lost | `NOT KNOWN`: the sensor changes its test colours; the four numbers say how. Many `lost`: the copy or the reader is too slow. A picture with wrong colours but an order: the log's four numbers. `stopped:` the step that failed |
| **11** run 4's arguments with `lga_lens=1` | for the main, the telephoto and the front camera six numbers of four digits, `a travel`, and three positions | `are not believable`: the six numbers say why (all `ffff`: nothing there; the main's are tried with the bytes of a word both ways). `does not get ready`: the wait, or another chip |
| **12** the same with `lga_lens=2`, in a quiet room | for each `driven`, then `sent to` the closest and back to infinity, `it follows`; a soft sound at most | `did not go where it was sent`: the measured position is in other numbers than the target, or the servo is not on; the lens is let go. The front's position is only said: compare its two |
| **13** run 10 with `lga_lens=2`: the back camera at something 20 cm away, then at the window; a tap on something near | sharp in under a second, both ways | always sharpest at the far end: infinity and the closest are the wrong way round. Sharp in the middle only: the stabiliser does not hold the lens in its middle |
| **14** run 10 with iOS's camera library of this version: the back camera, pinched slowly from 1x to 6x; then an app that lets one choose the lens | the picture changes to the telephoto's at about 4.5x and stays the same size; the app lists an ultra-wide camera, and its picture is wide | a jump in size at the change: say `lga_cam_tele=` 447 times the size after over the size before. No ultra-wide in the list: its line `the device made` in the log |
| **15** run 10 with iOS's camera library of this version, each camera in turn: a grey or white card in daylight, then under a lamp; something red, green and blue; the same with `cam_colour=0` and `cam_colour=2` on the command line | one line per camera, `the gn8's colours from its published matrices` (`imx712`, `3j1-tele`, `3j1-front`); the card grey in both lights; red, green and blue stronger than with `0` and not brighter than life | `sensor 0`, or no such line: the library or the kernel is an older one. The card green or pink in every light: the raw samples are not what the matrices were measured on; send a picture of the card with the log. Red and blue changed places: the colours' order (run 8) |
| **16** run 4's arguments with `lga_cam_factory=1` | for each camera `white under three lights: believable; the shading: believable, as brightness` (or `as a gain`: just as good) | `never written` for all four: the place is wrong. `its checksum does not fit`, front only and the shading only: what the sum covers was guessed wrongly. For the main camera both orders of its bytes were tried. Whatever is not believable is not used |
| **17** run 15 with `lga_cam_factory=2`: each camera held close before an evenly lit white wall or a sheet of paper, moved a little every second, ten seconds; then the grey card again | `the gn8's factory measurements: its lights taken, its shading taken`, then once per camera `raw frames have 1.0 of the module's shading, after ... views: corrected`; the wall as bright in the corners as in the middle | about `0.0` and `not corrected any more`: the raw frames come corrected from the sensor already, or the grid is something else. Between `0.3` and `0.7`: something in between; send the line. No such line: every view was too bright, too dark or the same. Corners that get worse on one side: the grid is turned or mirrored; send a picture of the wall. `too far from the model's`: the module's lights and the published matrices disagree by more than a quarter |
| **18** run 10 in the main camera: from a bright window to a dark corner and back, then the same with each camera | the picture gets to a usable brightness in about a second each time, both ways, and stays there; the Camera app's log line shows gains up to 44x on the main camera, 11x on the ultra-wide, 14x on the other two before the frames get longer | stays dark or bright: the exposure asked for never came back in the frames; send the log. Pumps up and down: the frames say an exposure they were not taken with (it counts on what was asked being seen three frames later) |
| **19** run 10 in the main camera, a minute, then a photograph; the same with `cam_fast=0`; then both again with `lga_cam_full=1` | the picture looks the same both ways but for less noise and no jagged edges; every ten seconds or so the log says `300 pictures, ...: ... ms each`, under 20, and `made a second`, 30 for each kind of picture the app asked for; the photograph's `made of every pixel in ... ms` is several times less than with `cam_fast=0` (which has only that line). With `lga_cam_full=1` still 30 a second and the phone no hotter: then whole pictures can be the default | another colour or brightness than with `cam_fast=0`: send both pictures. Slower than the Mac's numbers below by more than five times: the frame's memory is slow to read, not the arithmetic |
| **20** run 10 with each camera in a dim room, then by a bright window: hair or cloth, small print, something red on grey; the same with `cam_clean=0` and `cam_clean=2` | dim: less grain and hardly any coloured specks, with the print as legible; bright: edges a little clearer. The log's `ms each` at most a quarter more than with `cam_clean=0` | smeared, like a painting: the noise is less than it was taken for, the two numbers of a sensor stand the wrong way round or mean something else; send the raw noise (`camera_test noise all`). Grain as before: it is more than that. Bright lines beside dark edges: too much sharpening, use `cam_clean=2` |

`NOT EVERYTHING WENT OFF`, or `powering down:` followed by a reason, in any run: switch the phone off, and do not go on.

## What it will not do

- **Give a supply another voltage.** Each has one, checked against the stock tree's in the code that writes it; the power chip's own limits are read
  first, and an LDO they do not allow stays off. A supply that is found on at another voltage is left alone.
- **Write any other register of the power chips**, or switch the SLG51002's LDO 8, which nothing on this phone is on.
- **Stay on after a failure.** Whatever fails, what is on goes off, in the stock order, and the run ends.
- **Write a calibration memory.** Of the modules' factory memories the twelve bytes with the two ends of the lens's travel are read with `lga_lens=`, the
  white balance and the shading with `lga_cam_factory=`; never the first bytes, with the serial number. The numbers are one phone's own: they are not
  logged, not stored, and only iOS's camera program and root can ask for them. A lens chip is sent only what `lga_lens_may()` allows, register by register: not the registers its own permanent settings are changed with.
- **Send a lens past the two ends its module's factory measured**, or drive one whose ends are not believable or that does not follow.
- **Write outside the front end's own blocks that are named in `frontend/hakios.lga_fe.h`**, or give its writer an address that is not one of this
  driver's own pieces of memory. That memory is never given back, and a front end whose writer did not stop keeps its power.
- **Send a sensor a list of settings that does not begin and end as it should.** Then nothing at all is sent.

## What only a phone can answer

- Does the CPM let this kernel set the cameras' pads and LDO 22 of the second chip?
- Does the clock block drive a sensor's clock pad by itself? The stock tree also asks for the pad's own output enable, and for a drive strength;
  here the pad is only handed over.
- Does the main sensor answer over plain I2C? The stock phone runs its bus as I3C; its tree keeps settings for I2C, and those are used here.

- Is the front end's SMMU open after power-up, and are its writes seen through the caches? (runs 5 and 6)
- Are the ten bits of a sample the low or the high ones, and which of the four places is which colour? (runs 6 and 8)
- Does the copy of a picture keep up with 30 frames a second, and iOS's side with four cameras' sizes? (run 10)
- In which order does the main lens chip give its bytes, and does its module's travel fit in 12 bits? (run 11)
- Does the front's lens take 14 bits? Its two ends say so when one is above 4095. (run 11)
- Do the published colour matrices fit these raw samples: is a grey card grey, in daylight and under a lamp? (run 15)
- Are the modules' factory measurements where they were said to be, and do the two that have a checksum fit it? (run 16)
- Is the shading grid a brightness, does it lie the same way up as the picture, and do the raw frames still have that shading? The first is judged from the
  numbers, the last from the first frames, the way up by nothing but a look at a wall. (run 17)
- Does the receiver's reset state of the settings nobody writes (bus lengths, watermarks) do for a full picture?

## iOS's side

`userland/src/camera_device.c` offers iOS what the kernel says there is: the back camera (which changes to the telephoto by itself, as far in as the kernel's
`kern.hakios.camera_tele_zoom` says), the front, the telephoto and, with `kern.hakios.camera_ultrawide`, the ultra-wide as cameras of their own. Their formats are
those of the iPhone the system is for (`tools/ios27/camera/camera_formats.c`; `docs/ios27/CAMERA.md`).

**Colours.** Each frame's header now says the sensor's own number (`reserved[0]`; 0 from the other phones' kernels, for which nothing changes), and
`userland/src/camera_sensor.h` has a row for each of the four cameras: the two matrices, under a filament lamp and under daylight, that a DNG of this very
model and camera gets from Adobe's converter, as published (the source is with the table). From them come a colour matrix for each colour temperature and
the line of lights the white balance keeps to. They are the model's, not one phone's, and **no picture has been through them on a phone**. To replace them:

| | |
|---|---|
| a tuning file | `/private/var/hakios/camera/camera-gn8.isp` (main), `camera-imx712.isp` (ultra-wide), `camera-3j1-tele.isp`, `camera-3j1-front.isp`. `tools/camtuning-dng.py PICTURE.dng OUT.isp` makes one from a raw picture the same phone took under Android; it reads the colour matrices and nothing else |
| `cam_colour=0` | no matrix, the sensor's colours as they are: how it was |
| `cam_colour=1` | the default: the file, else the table |
| `cam_colour=2` | a guess of usual strength that is no sensor's own, to compare with. A sensor without a row gets it too |

**The module's own measurements** (`lga_cam_factory=2`). The factory looked at a white through each module under 5800, 4000 and 3100 K, and at a flat field at
17 x 13 points for each colour. `drivers/camera/lga/factory/` reads both and believes them only if they look like a camera's: the ratios are those of the
levels beside them, warmer light is redder, neighbours are near one another, the extreme is near the middle and the same way in all four colours.
Then `userland/src/camera_factory.c`:

- moves the published lights by what the module differs from the model, if that is no more than a quarter; else they stay;
- corrects the shading, at most four times, for the part of the lens's picture the frame shows;
- **checks that against the raw frames**: how much darker the frame is towards its edges is held to how much darker the grid says it should be. Evenly lit
  views count for much and streets for little; when enough of them agree, the log says which part of the shading the frames have, and
  under 0.4 the correction is switched off for as long as the program runs.

A tuning file's own shading, if it has one, wins. The light the grid was measured under is not known; it is used for all.

**Exposure and white balance.** The two loops are `userland/src/camera_loops.c`, for every phone; what they have to know of a sensor is in its row of
`camera_sensor.h`, each number with the reason for it: the shortest exposure, how much gain before frames get longer (where the noise of a middle grey is an
eighth of it), how far the white balance may go, and the scale of the lux index. The noise they come from is a pair of numbers for each sensor
in the phone's own camera library; which of the two is which is a guess. The usual limits, those of the Galaxy S9, would not have done here: this driver's sensors
take a gain in steps, and give 299 where 300 was asked, for which the loop would have waited for ever; and the main camera takes no exposure under 16 lines. A
camera's first picture starts with the white balance of a light of 5000 K, and one that is switched to with that of the camera before.

**From raw samples to a picture.** On the processor, and by one of two ways: `userland/src/camera_isp.c`, the Galaxy S9's, one pixel at a time; or
`userland/src/camera_fast.c`, the same steps eight pixels at a time (NEON), each picture in eight pieces over the cores. The second also averages the cells it
does not need instead of leaving them out, which makes a small picture less noisy. `cam_fast=1`, the default, is the second for sensors that say their number (this
phone's); `cam_fast=0` the first for all; `cam_fast=2` the second for all. Its pictures are held to a plain one worked out in floating point: two levels at
most from it (`tools/camera-fast-test.sh`).

Measured on a **Mac mini (M1), not the phone**, with a made-up frame, while other work ran on the machine (`tools/camera-fast-test.sh bench`); milliseconds a picture over
all cores, the median and the best. Thirty pictures a second leave 33.

| Frame to picture | `camera_fast.c` | `camera_isp.c` |
|---|---|---|
| 4000 x 3000 to 1920 x 1440 | 11.3, 5.0 | 28.2, 14.3 |
| 4000 x 3000 to 3840 x 2160 | 17.0, 10.3 | 29.8, 23.3 |
| 4000 x 3000 to a photograph of 4032 x 3024 | 21.1, 15.9 | 189.3, 156.7 |
| 2000 x 1500 to 1920 x 1440 | 7.7, 3.8 | 13.2, 9.3 |

On one core the first line's best is 10.5. The Pixel's cores are slower and iOS wants two pictures of most frames, so whole pictures stay behind
`lga_cam_full=1` until run 19 has been seen. The BGRA pictures some apps ask for are still made by `camera_isp.c`.

**Noise and edges.** `userland/src/camera_clean.c` goes over the finished lines once. How much of a difference between neighbours is noise is worked out for each
brightness from the sensor's two numbers, the frame's gain, the white balance, the colour matrix, the curve and the number of samples in a pixel; towards the
corners it is more, by the shading's correction. Below that a pixel's brightness is drawn to its neighbours' and its colour to that of the sixteen around it that are like
it; above it, it is an edge and raised a little, less in the dark. `cam_clean=1` is the default for sensors with a row in `camera_sensor.h`, `cam_clean=2` takes the noise out and
leaves edges as they are, `cam_clean=0` does nothing. It needs `cam_fast=`'s pictures. **That a sensor's two numbers are its noise is a guess**, and with it how strong this is.

With frames made to have that noise (`tools/camera-clean-test.sh`), the noise worked out is the noise in the picture, to within a factor of 1.6 at worst, and of it 0.58 is left in Y and
0.42 in the colours. A whole frame's work as `camera_device.c` does it, one step after another, on the **Mac mini, not the phone**, with 30 other jobs waiting for its 8 cores
(milliseconds, the median and the best):

| | 4000 x 3000 | 2000 x 1500 |
|---|---|---|
| the samples copied | 0.8, 0.3 | 0.2, 0.1 |
| exposure and white balance measured | 3.0, 1.2 | 1.0, 0.3 |
| sharpness measured, for the focus | 0.8, 0.8 | 0.7, 0.2 |
| two pictures, 1920 x 1440 and 1440 x 1080, `cam_clean=0` | 28.6, 8.0 | 25.9, 8.9 |
| ... `cam_clean=1` | 30.6, 9.2 | 25.8, 10.8 |
| **the whole frame, `cam_clean=1`** (33.3 are there) | **35.2, 11.6** | **27.6, 11.3** |

So it fits three times over on a machine that has the time, and the noise costs one or two of those milliseconds; on one as busy as that, a whole frame did not fit in the median.
What the copy costs on the phone, whose frames come from the camera's own memory, and what the kernel does for a frame are not in it.

**The same on the graphics chip.** Not yet: the project's own Metal driver for it runs compute kernels on a host only, and on the phone it is off. When it does run
there, this is the place and the shape:

- *Where*: `render()` in `camera_device.c`, before the picture is cut into eight pieces for the cores. The chip makes a whole picture or says no, and then the cores
  make it. `isp_draw` (`camera_isp.h`) is the call's shape, with `first_row` 0 and `end_row` the height. Not from `isp->fast`: that is called once for each piece.
- *In, the frame*: ten-bit samples, four in five bytes, `stride` bytes a line. Today they are read behind a short header into ordinary memory; a buffer
  the chip takes without a copy has to start on a page of 16 KB and be whole pages, so the samples need a start of their own.
- *In, the numbers*, one small buffer a picture: the part shown (`isp_part()`), turned or not, the order of the colours, the black level; white balance, digital
  gain and the cut at the least-gained colour's white; the matrix, nine numbers; the shading, 3 x 13 x 17; the range. The curve is `isp->gamma`, 4096 bytes that never change.
- *Out*: Y, then Cb and Cr, as plain buffers. The picture's own planes can be given to the chip as they are if their lines are a multiple of 256 bytes long;
  otherwise into memory of its own and copied. A kernel that writes to textures of one and two bytes a pixel has no test in the driver yet; one that writes to buffers has.
- *The steps* are those at the head of `camera_fast.h`, and its test says what the picture has to be: any other way can be put in place of
  `isp_fast_nv12` there and has to stay within the same two levels.
- *Is it worth it*: only if the processor's way costs too much heat or misses frames in run 19. The frame has to be copied or shared, and the chip woken, thirty
  times a second; what is gained is the cores' time.

## What is next

The Camera app's 0.5x: iOS has it only on a camera made of several (`Back Triple Camera`), whose streams have to run at the same time and in step; this
driver runs one sensor at a time. Then the flash with a photograph, the stabilisers.
