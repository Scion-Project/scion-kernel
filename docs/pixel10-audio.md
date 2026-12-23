# The Pixel 10's audio: what is where, and what stops the first sound

The Pixel 10 (`frankel`, Tensor G5) does not play or record anything here. Its samples go through a processor of the
SoC that only runs firmware Google has signed, and this project neither ships nor loads that firmware. This page is
the wiring as public sources give it, what is written for the part the kernel can reach, how the rest would be
driven, and what would have to change. **Nothing on this page has been run on a phone.**

## The wiring

| Part | Control | Samples | Reached by the main CPU |
|---|---|---|---|
| Two speaker amplifiers, Cirrus Logic CS35L43 (left, right) | SPI bus 18 (`0x0db13000`), selects on `aoc_pinctrl` pads 42 (left) and 41 (right); one reset, `lsion_pinctrl` pad 6, low; one interrupt, `cpm_pinctrl` pad 41, open drain | TDM, DSP A, from the AoC: pads 47 to 50 of `aoc_pinctrl` | control yes, samples **no** |
| Three microphones, PDM | none: they are a clock and a data line each | PDM blocks of the AoC, pads 0 to 7 of `aoc_pinctrl` | **no** |
| Hearing-aid coil amplifier | an enable on a pad of the PMIC | from the AoC | the enable alone |
| Codec | there is none | the AoC mixes and routes | |
| DisplayPort audio | a block of its own, disabled in the device tree | from the AoC | not without a display on USB-C |

The AoC ("always-on compute") is a processor with its own DSP beside the main CPUs. On Android the sound driver is a
client of it: every PCM device in the device tree is a `google-aoc-snd-*` node, and there is **no I2S, TDM or PDM
controller in the tree that the main CPU could drive**. That is also why there is no "audio port driver" for the SoC
here: there is no such block to write one for. The four TDM pads can be put on five functions (an interrupt of the
AoC's, its TDM, its two SoundWire ports, its fast interrupt), none of which is a serial block of the main CPU's.

The amplifiers have no clock of their own either: their PLL runs from the port's bit clock (6.144 MHz as Android sets
it: 48 kHz, four slots of 32 bits, 16-bit samples, two channels), and the chip has no tone generator. So a
"beep from the amplifier alone" does not exist.

## What is written

| File | What |
|---|---|
| [`drivers/audio/codec/cs35l43/hakios.cs35l43.h`](../drivers/audio/codec/cs35l43/hakios.cs35l43.h), `hakios.cs35l43_regs.h` | the amplifier in plain C: its messages, its ID, set up, on, off, its protections' events; one gate every write goes through. `tools/cs35l43-test.sh`: a model of the chip that works out how loud it could be after every message, and 53 mistakes each caught |
| [`drivers/audio/codec/cs35l43/hakios.lga_amp.c`](../drivers/audio/codec/cs35l43/hakios.lga_amp.c) | the two chips on this phone (`lga_amp=`): 1 a look, 2 set up and muted, 3 asked to turn on, muted, which without a bit clock has to be refused. Ends with both in reset |
| `drivers/soc/lga/spi/hakios.lga_spi.c` | SPI bus 18 beside the modem's: its set of pads, two selects, started only when the amplifiers' driver asks |
| `drivers/soc/lga/gpio/hakios.lga_gpio.c`, `hakios.lga_pad.h` | the AoC's pin controller, whose eighteen shared pads have a second page of registers |

`lga_amp=` needs `lga_cpm=3 lga_gpio=2 lga_spi=3`. It is in the frankel kernel and does nothing without its argument:
there is nothing to turn on by default while nothing can play. `/dev/hakios-audio` has no sink on this phone.

## The limits, and why they are what they are

On Android a program of Cirrus's in each amplifier's DSP estimates the speaker's temperature and travel from the
measured current and voltage, and holds the signal back. The program and its tuning are the vendor's files and are not
used. Without them nothing knows when a speaker is in danger, so the limits are ones no sample can get past:

| Limit | Here | The chip can | Why |
|---|---|---|---|
| Amplifier gain | 5 dB at most | 20 dB | with the next line, 27 dB under full scale at 20 dB and 0 dB: 1/500 of the power |
| Volume | -12 dB at most | +12 dB | the least that has a margin of its own should the gain read back wrong |
| Boost converter | never on | on, 4 A as Android sets it | the output stage never has more than the battery's voltage; its peak current is set to its least, 1.6 A, all the same |
| High-pass filter | always in | can be left out | no DC reaches the voice coil |
| DC watchdog | always on, its threshold 1 at most | can be off; up to 40 | mutes a stream that is DC |
| Current, voltage, temperature, battery and boost measurements | always on | can be off | the chip's own short, over-temperature and brown-out guards work with them |

The gate (`cs35l43_update`) works out the whole register before it writes and refuses a value outside these; turning on
reads them all back first, because a chip that lost its supply for a moment is back at its reset gains. The output stage
comes on in silence, and a protection that trips there turns the chip off before any volume. Never written: the chip's
one-time memory (`0x400` to `0x51c`), its test and user keys, its override register (`0x2020`, which can tell it to
ignore its protection), the release of a tripped protection (`0x2034`), its DSP, and any calibration.

These are for a first sound. Before they are raised, the same work the Galaxy S9 needed has to be done here: the
speakers' guard (`hakios.guard.c`) with this phone's speakers' numbers, and the measured current and voltage read back.

## How the AoC would be driven

What follows is a design, from Google's published kernel modules; none of it is written as code. The Trusty link it needs is
(`drivers/soc/trusty/`).

**Loading.** The kernel's part is a copy and two requests; the decision is the secure side's.

1. Power: the AoC's subsystem on (CPM subsystem 0), a zero to the AoC's low-power block at `+0x480`, and two sensor
   supplies on (1.8 V, then 3.3 V), which the firmware expects.
2. The image into the memory reserved for it (`0x8d200000`, 48 MiB). It starts with a 4 KiB header with the signature,
   which goes elsewhere in memory; where the shared area starts is a field of the image.
3. A request to the GSA (Google's security core), command 90, "load the AoC's firmware", with the addresses of header
   and body. The GSA checks Google's signature. An image it does not accept does not run.
4. In the shared area, a block of parameters: the number `0x0a0cda7a`, a count, a length, and 28 entries of key, size and value:
   the board, the reserved memory's address and size, the heaps for sensors, playback (16 KiB) and capture (64 KiB), a
   random seed, whether the GSA is in use.
5. Over Trusty, `com.android.trusty.gsa.hwmgr.aoc` is told to start it (command 1 with 1; 0 asks for the state: inactive, loaded, running).
6. The AoC is up when the shared area starts with `0xa0c00a0c`.

**Talking.** After that number comes a small control block: versions, the count, size and place of the services'
headers. A service has a 32-byte name, flags, and two regions, one each way, each with an offset, a size, a count of
slots, two counters and two positions. There are two kinds that matter:

- a **queue** of fixed slots, each message with an 8-byte header whose first two bytes are its length; writing one rings a doorbell
  in the mailbox the service's flags name;
- a **ring** of bytes, whose counters count bytes; it rings the doorbell only if its flags say so.

The AoC sees the reserved memory at `0x98000000`, so addresses given to it are translated. The mailboxes are twenty
pages from `0x0b4a0000`.

**Playing** and **recording** are laid out step by step in [the next section but one](#the-phones-own-firmware-can-it-be-used).
In this kernel that would be three pieces, in the layers of [architecture.md](architecture.md): the shared area as a codec with a model (`drivers/soc/aoc/`), the
loader and mailbox beside it, and an audio client that gives `/dev/hakios-audio` its sink through the speakers' guard,
as `hakios.exynos_abox.c` does on the Galaxy S9.

## What blocks it

**Google's signed AoC firmware has to be loaded, accepted by the GSA and running before the first edge of the
amplifiers' bit clock or of the microphones' clock.** There is no second way in:

| Tried on paper | Why not |
|---|---|
| Another block of the SoC on the TDM pads | the pads have no such function, and the device tree no such block |
| The pads as plain pads, clocked by the CPU | 6 million clocks a second, without jitter, each a write to a slow peripheral bus; an amplifier that loses its PLL in the middle of a sample is not a safe thing to try on a speaker |
| A tone from the amplifier | it has none; its DSP needs a program, and the only one is the vendor's |
| Firmware of our own on the AoC | the GSA checks the signature |
| The PCM registers of the AoC written from the main CPU | not in any public source, and its domain is the firmware's |

What would unblock it is the owner's decision to let the phone's own firmware be used, and then an answer to why it did not come
up on the one phone where a kernel other than Android's tried. Both are the next section.

What can make sound without the AoC, later: USB-C headphones through the USB host controller, and Bluetooth (its driver is
[written, not run on a phone](pixel10-bluetooth.md); no sound goes through it yet).

## The phone's own firmware: can it be used?

The question: the AoC with its stock, signed firmware, unchanged, read at run time from the phone's own Android partition, as
the GPU's is ([`hakios.lga_gpu_fw.h`](../drivers/soc/lga/gpu/hakios.lga_gpu_fw.h)). Nothing of it would be in this repository, and
the signature check would stay as it is: the GSA does it, and this kernel only hands the file over.

**The answer: loading it looks feasible; that it then runs is not shown.** On a Pixel 10 Pro the GSA accepted the stock file from
a kernel that is not Android's, twice, and the secure side reported the AoC running. In both boots the firmware then
said nothing for the 12 seconds it was given, and its port's notes have no cause yet. So the first
half is known to work on the sister phone and the second half is open.

How each point is known: **source** is Google's published kernel modules or the stock device tree, read; **10 Pro** is a line a
Pixel 10 Pro printed, in the public notes of its port (see Sources); **guess** is a conclusion of ours. Nothing is from a Pixel 10.

### Who loads it, who checks it

| Point | Known from |
|---|---|
| Android's kernel driver loads the firmware. It asks for the file `aoc.bin`; whether by itself at start or when told through sysfs is a setting, off unless given | source |
| The file is `vendor/firmware/aoc.bin` on this phone | the file list of LineageOS's device tree for it |
| The driver refuses a file that has no signature, before the GSA sees it | source |
| The GSA copies the header, checks it, closes the body's memory to everyone else, checks the body, and leaves it ready to start. The body stays closed afterwards; the header's copy can be thrown away | source |
| The body has to be where the signed header says; that is the reserved memory's start | source |
| There are two headers: 4 KiB (command 90), and 20 KiB with a second, post-quantum signature (another command, with the sizes too). The file says which it has | source |
| The 10 Pro's file has the 4 KiB header, is 24.8 MB, and was accepted in 50 ms with command 90 | 10 Pro |
| This phone's file has the same header | guess |
| An unlocked boot loader does not make the GSA refuse Google's own file | 10 Pro: it was started with `fastboot boot` |
| Starting is a message to Trusty, not to the GSA's mailbox | source; 10 Pro |

### Does the boot loader leave it running?

| Point | Known from |
|---|---|
| Google's driver has no path for an AoC that already runs: it always loads | source |
| Its power domains are on from the start; that is power, not firmware | source, the device tree |
| Asked at the start of a boot, the secure side answers 0, "inactive", and the shared area's first word is 0 | 10 Pro, two boots |
| The same on this phone | guess, a strong one; the first test below asks |

So there is nothing to attach to: whoever wants the AoC has to load it.

### Mailboxes, queues, rings

| Point | Known from |
|---|---|
| Twenty mailbox pages from `0x0b4a0000`, 4 KiB apart, one interrupt each (SPI 0 for the first). They carry no message (`payload-size` 0): they are doorbells, in both directions. The block is the one [`hakios.mba_q.h`](../drivers/soc/lga/cpm/hakios.mba_q.h) describes; the twentieth is the AoC saying it crashed | source |
| The first interrupt after the start, with the number `0xa0c00a0c` in the shared area, means "up" | source |
| Which mailbox a service uses is in its flags: the low byte is the mailbox, the next one its number for sorting (255: the same) | source |
| A queue message rings the doorbell; bytes put in a ring do not, unless the ring's flags ask for it | source |
| How far a ring was played or filled is read from its counters. Android looks every 10 ms unless the service has an interrupt of its own | source |
| Every command is answered in the queue it went to. Four bytes back are an error code. No answer in time and Android restarts the AoC | source |

**Playback**, by command number (all to `audio_output_control`; source):

| # | Step | Command |
|---|---|---|
| 1 | the ring of `audio_playback`*n* emptied | none: its counters |
| 2 | the endpoint *n* set up: rate, sample size, fixed or floating point, channels, playback; then its buffer | 206, then 298 |
| 3 | the endpoint bound to the speakers' sink (number 0, which is the first TDM port) | 271 |
| 4 | samples written into the ring, the write counter moved on | none |
| 5 | the source on | 201 |
| 6 | to stop: the source off, the binding taken away | 201, 271 |

No command says what the TDM port looks like: the driver's port functions are empty, so slots and bit clock are fixed inside the firmware (guess), and
the amplifiers have to be set to match it (source: the device tree's numbers in [the wiring](#the-wiring)).

**Capture** (all to `audio_input_control`; source):

| # | Step | Command |
|---|---|---|
| 1 | which microphones and in what order, rate, format, periods of 10 ms, four of them | 224 |
| 2 | the microphones on, the built-in ones as the input | 208 |
| 3 | the ring of `audio_capture`*n* emptied, then the data started | none, then 293 |
| 4 | samples read out of the ring, the read counter moved on | none |
| 5 | to stop: the microphones off | 209 |

Android can also power each microphone by itself (203); whether the firmware has them on without it is not known.

### What stands in the way

1. **It did not come up on the 10 Pro.** The load was accepted, the start was answered with "running" (2), and the first word of the shared
   area still was the parameter block's number, `0x0a0cda7a`, 12 seconds later. The port's notes name two differences from
   Android, neither shown to be the cause: Trusty's own interrupt was not served, so its calls ended by running into their time limits (the
   start took 3 s, on Android 12 ms); and three of the 28 parameters were 0 where Android has values (the chip's revision, its product,
   and one that by its name is about calls and the memory). Our Trusty link is polled too, so the first of the two is ours as well.
2. **Two supplies.** Android turns on the sensors' 1.8 V and 3.3 V before it loads. Both were off at the start on the 10 Pro. This project does
   not write to a rail without the owner's word, so a load has to wait for that.
3. **What it takes over.** Once it runs, the pads of the touch screen and of the sensors are the AoC's (source: its device tree node and pin tables), and
   a touch driver of ours would lose its bus or have to ask for it. The sensors' driver (`lga_sensors=`, [pixel10-sensors.md](pixel10-sensors.md)) stops by itself when it sees that.
4. **The file has to be there.** 24.8 MB is a lot for a boot image; it would be read from the root file system at `/fw/`, as the GPU's file is.
5. **Protection of the speakers** stays what it is above: the limits are in the amplifiers and hold whatever the AoC sends.

### The first test: is the AoC alive?

Read-only as far as the AoC goes: nothing loaded, started, or switched. Both steps use the Trusty link that is already in the kernel.

| Step | What | Code | A good answer |
|---|---|---|---|
| A | boot with `trusty=2 trusty_port=com.android.trusty.gsa.hwmgr.aoc` | none, it exists | the service opens the channel |
| B | on that channel, one message of two words, {1, 0}: "what state is the AoC in?" The answer is three words: the command with its top bit set, an error, the state | about a page, and a model of the service to test it on a computer | 0 inactive, 1 loaded, 2 running |

Step B is to have no way to send anything but the 0: the same command with a 1 is the start. The shared area is not read, whatever the answer:
that is a separate step, and only worth it if the state is 2. What is not read-only is the link itself: Trusty keeps the message pages it is given until the
next boot, as with the GPU's service.

- **0** (expected): the page above holds on this phone, and the next step is the owner's to allow: supplies, load, start, each a boot of its own.
- **2**: the boot loader does leave it running, and a client could attach without loading anything. That would change this page for the better.
- **No channel**: the service has another name here, or wants something first; nothing else can be tried.

## Open until a phone has run it

- Do the amplifiers have power? Their 1.8 V is a rail they share with the display, and no rail is switched here. If `lga_amp=1` says
  "nothing answers", this is the first suspect; which rail is on is a question for the CPM, and a write to one needs the owner.
- Their ID. Cirrus's driver prints it and compares it with nothing; `0x35a43` and `0x35a430` are taken.
- Whether bus 18's pads work as set: the stock tree also changes their drive strength and output enable.
- Whether the AoC's pin controller can be reached with nothing running on the AoC. Its subsystem is on from the start in the stock tree.
- What `lga_amp=3` says. "No bit clock at the amplifier's port" is the expected answer and would confirm this page.
- For the first sound only: whether the output stage works from the battery with the boost off, whether the one test register the
  vendor's driver writes around playing (`0x2084`, behind a key) is needed, which slot is whose, and what level these limits give.

## Sources

The phone's stock device tree, from Google's factory image CP3A.261005.005 (read, not redistributed). Google's kernel modules for the
phone as GrapheneOS mirrors them (`kernel_pixel_6.12` at `5940a3171fc6`, `private/google-modules/`): `amplifiers/cs35l43` and `aoc`
(GPL-2.0), `aoc_ipc` (GPL-2.0 or Apache-2.0), `gsa`, and the pin tables of `pinctrl-lga.c`. All were read for facts: addresses, field
meanings, orders. No code of theirs is here, and no firmware or tuning.

The Pixel 10 Pro's part: its port's public notes, `TheAndersMadsen/ios-on-pixel-10` at `803ec976174e` (Anders Madsen), read for facts:
`devices/blazer/evidence/a7-aoc6-r3.txt` and `a7-aoc13-tlog-r1.txt` (the two boots' lines), `NOTES.md` (item 5, the differences from
Android), `research/ios26-hw-investigation-r1/AOC.md`. The firmware's place in the vendor partition:
`LineageOS/android_device_google_muzel`, `frankel/proprietary-files-vendor.txt`.
