# The Pixel 10's audio: what is where, and the way to the first sound

The Pixel 10 (`frankel`, Tensor G5) plays and records through a processor of the SoC, the always-on core, that only runs firmware
Google has signed. This project ships none of that firmware; it loads the phone's own ([pixel10-aoc.md](pixel10-aoc.md)) and is its
client. Speakers and microphones are written up to iOS's `/dev/hakios-audio` and `/dev/hakios-mic`, off until asked for. **Nothing on
this page has been run on a phone.** What is known to work is known from the Pixel 10 Pro Fold, whose Linux has played and recorded
with the same chips, the same commands and the same order.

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
| [`drivers/audio/codec/cs35l43/hakios.cs35l43.h`](../drivers/audio/codec/cs35l43/hakios.cs35l43.h), `hakios.cs35l43_regs.h` | the amplifier in plain C: its messages, its ID, set up, on, off, its protections' events; one gate every write goes through. `tools/cs35l43-test.sh`: a model of the chip that works out how loud it could be after every message, and 55 mistakes each caught |
| [`drivers/audio/codec/cs35l43/hakios.lga_amp.c`](../drivers/audio/codec/cs35l43/hakios.lga_amp.c) | the two chips on this phone (`lga_amp=`): 1 a look, 2 set up and muted, 3 asked to turn on, muted, which without a bit clock has to be refused. Ends with both in reset. For the sound: both on, both off (`hakios.lga_amp.h`) |
| [`drivers/audio/aoc/hakios.lga_sound.c`](../drivers/audio/aoc/hakios.lga_sound.c) | the steps of a first run (`lga_sound=`), the tone, and what iOS plays |
| `hakios.lga_sound_play.c`, `_mic.c`, `_ctl.c` beside it | the playback's ring, kept 50 ms ahead and through the guard; the microphones; one command sent and answered |
| `hakios.aoc_sound_cmd.h` beside it | the commands and what their answers mean, in plain C |
| `drivers/audio/hakios.sound_feed.h` | iOS's volume, the sink's ring and the test tone, which the Galaxy S9's driver now uses too. `tools/sound-feed-test.sh` holds it against the S9's samples as they were, bit for bit |
| `drivers/soc/lga/spi/hakios.lga_spi.c` | SPI bus 18 beside the modem's: its set of pads, two selects, started only when the amplifiers' driver asks |
| `drivers/soc/lga/gpio/hakios.lga_gpio.c`, `hakios.lga_pad.h` | the AoC's pin controller, whose eighteen shared pads have a second page of registers |

`lga_amp=` needs `lga_cpm=3 lga_gpio=2 lga_spi=3`. `lga_sound=` needs those, `lga_aoc=5` and what that needs, and no `lga_amp=` (the
amplifiers have one user at a time; it is refused). `tools/lga-sound-test.sh` runs all of `drivers/audio/aoc` and the amplifiers' driver as they
are against a made-up always-on core, two made-up amplifiers and a made-up iOS: 80 scenarios, and 92 mistakes each caught.

## The first runs

One step at a time, and the next one only if the log of the one before is as described. Each does what the ones before did. The line for all
of them, with what [pixel10-aoc.md](pixel10-aoc.md) needs: `lga_cpm=3 lga_gpio=2 lga_spi=3 trusty=2 lga_aoc=5 lga_sound=N`.

| `lga_sound=` | What happens | A good log |
|---|---|---|
| 1 | nothing is sent. The four services are looked for, for two minutes at most | four lines `... a ring` or `a queue` with sizes that are not 0 |
| 2 | one question, which changes nothing | `the always-on core answers: its sound processor's state is ...` |
| 3 | **both amplifiers are put in reset**, whatever the boot loader left them in, that is read back at the pad, and they stay there; then three seconds of silence are played | `the core took 192000 bytes a second`, or within a hundred or so of it; `ran out of them 0 times` |
| 4 | the same with both amplifiers on and muted | the same line with `the amplifiers: on, muted`. A click in the speaker is possible |
| 4 with `lga_sound_tone=1` | **the first sound**: one second of 1 kHz in the middle, very quiet | the same with `on, with the tone`. Hold the phone to the ear; nothing at all to hear is a possible result too |
| 5 | what iOS plays. The amplifiers come on when there is sound and go off after three seconds of silence, or when iOS mutes | `iOS plays: the amplifiers are on`, then a line every five seconds |

| Argument | |
|---|---|
| `lga_sound_mic=1` | with it steps 3 and 4 also listen for two seconds and say how loud each microphone was, keeping no sample; at step 5 iOS can record. `3`: iOS may pick the top microphone as well; `9`: both on two channels |
| `lga_sound_below=N` | step 5: how far under their cap the amplifiers stay, in eighths of a dB. 96 (12 dB) if not given. More is quieter; 0 is the cap itself, which no argument moves |

| The log says | It means |
|---|---|
| `the core took` some other number of bytes | the format is not what was asked for. Do not go on to step 4 |
| `the core took 0 bytes` or `the always-on core takes no samples` | the source did not start, or the speakers' port is asleep |
| an amplifier has `no bit clock` or no lock | the port does not run, or not at 6.144 MHz. Neither amplifier was opened |
| `step N is over:` and something of `lga_spi`, `lga_gpio` or the bus, before anything was played | the amplifiers could not be put in reset, so the port was not started. What SPI bus 18 said is further up |
| `the amplifiers' reset does not go low` | lsion pad 6 was driven low and does not read so: something else holds it, or it is not their reset. The port was not started |
| the amplifiers are on and nothing is heard at the tone | it may be too quiet, or [the test register](#open-until-a-phone-has-run-it) is needed. `lga_sound_below=` does not change the tone |
| `the always-on core refuses` a command | its number and the firmware's error; everything done so far is taken back |
| `failed 3 times in a row` | no more is tried until the next start |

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

Three more things stand in front of the amplifiers at `lga_sound=5`, and the first two at the tone as well:

- **the guard** (`hakios.guard.c`, the Galaxy S9's) has every sample before the ring gets it, whoever made it: a high-pass at 200 Hz, three
  averages of the power, a peak limiter, all at their most careful;
- the tone is 20 dB under full scale and 24 dB under it again in the amplifier, with 20 ms up and 20 ms down;
- what iOS plays stays another 12 dB under the volume's cap (`lga_sound_below=`).

The gate (`cs35l43_update`) works out the whole register before it writes and refuses a value outside these; turning on
reads them all back first, because a chip that lost its supply for a moment is back at its reset gains. The output stage
comes on in silence, and a protection that trips there turns the chip off before any volume. Never written: the chip's
one-time memory (`0x400` to `0x51c`), its test and user keys, its override register (`0x2020`, which can tell it to
ignore its protection), the release of a tripped protection (`0x2034`), its DSP, and any calibration.

Both amplifiers are locked to the bit clock before either opens, so that a clock that is wrong is found while both are still shut, and to stop
they go off first, while there still is a clock.

These are for a first sound. Louder needs one of two things, and neither is here:

- **the phone's own protection, loaded at run time.** Cirrus's program, this phone's tuning of it and each speaker's own calibration are files on
  the phone's vendor and persist partitions. The kernel can read files from there (`hakios.vendor_file.h`), so they could be loaded into the
  amplifiers' DSPs unmodified, as the always-on core's firmware is, and nothing of them would come into the repository. What it takes: the
  loader for the DSP, the calibration read from the phone and **never** made or written here, a check that the program runs and says so all the time,
  and the amplifiers off the moment it does not. Android opens the gain (17 dB on the Fold) only behind it; without it the Fold's Linux stays at
  1 dB. **Left out on purpose; it is for the phone's owner to decide.**
- the guard with this phone's speakers' numbers, and the current and voltage the amplifiers measure read back, which is what the Galaxy S9 needed.

## Why through the always-on core

The samples and both clocks come from it, and it runs only firmware signed by Google. This kernel loads the phone's own, unmodified firmware from its
vendor partition, has the phone's security processor check it, and starts it: [pixel10-aoc.md](pixel10-aoc.md).

There is no other way in:

| Tried on paper | Why not |
|---|---|
| Another block of the SoC on the TDM pads | the pads have no such function, and the device tree no such block |
| The pads as plain pads, clocked by the CPU | 6 million clocks a second, without jitter, each a write to a slow peripheral bus; an amplifier that loses its PLL in the middle of a sample is not a safe thing to try on a speaker |
| A tone from the amplifier | it has none; its DSP needs a program, and the only one is the vendor's |
| Firmware of our own on the AoC | the GSA checks the signature |
| The PCM registers of the AoC written from the main CPU | not in any public source, and its domain is the firmware's |

What can make sound without the AoC, later: USB-C headphones through the USB host controller, and Bluetooth (its driver is
[written, not run on a phone](pixel10-bluetooth.md); no sound goes through it yet).

## How the firmware is asked to play and record

By command number, one at a time, each answered on the service it went to; a status under 0, or four bytes alone, is a refusal. How far a ring was
played or filled is read from its counters. The order is the one that ran on the Fold; every command that was taken is taken back in the opposite
order, also when a later one is refused.

**Playback** (`audio_output_control`, the samples into `audio_playback1`):

| # | Step | Command |
|---|---|---|
| 1 | the entry point 1 set up: 48 kHz, 16 bits, two channels, playing; then its buffer, four periods of 10 ms | 206, 298 |
| 2 | the speakers' sink, number 0, awake | 270 |
| 3 | the entry point tied to it; its volume, always 1000 | 271, 209 |
| 4 | 50 ms of samples in the ring, then the source on. From here on there is a bit clock | 201 |
| 5 | samples, kept 50 ms ahead | none |
| 6 | to stop: the ring played empty, the source off, the tie undone, the sink idle | 201, 271, 270 |

No command says what the port looks like: slots and bit clock are fixed inside the firmware. The left amplifier plays slot 0 and the right one slot 1.

**Capture** (`audio_input_control`, the samples out of `audio_capture0`):

| # | Step | Command |
|---|---|---|
| 1 | power for the bottom (0) and the top (1) microphone | 203 twice |
| 2 | the DC filter, the level (22 dB) | 252, 233 |
| 3 | the format, the buffer, which microphone is which channel | 224, 359, 233 |
| 4 | the recording started, the ring emptied, the samples started | 208, 293 |
| 5 | to stop: the recording, then each microphone's power | 209, 204 twice |

The phone has a third microphone; what it hears nobody has described, and it stays off.

**Bluetooth, USB-C and calls** are other sinks of the same mixer: 2 is Bluetooth, 3 USB, 4 the modem. Bluetooth sound is the same path with another
sink number, but it also needs the Bluetooth chip's own sample port given to the always-on core, and iOS's routing told that it exists. Not written.
Calls: the route needs the modem first.

**Three commands in a row without an answer** and the always-on core is taken for crashed; playback and recording stop, the amplifiers go off, and
they come back when it does (`lga_aoc_restart=`).

## Open until a phone has run it

- Do the amplifiers have power? Their 1.8 V is a rail they share with the display, and no rail is switched here. If `lga_amp=1` says
  "nothing answers", this is the first suspect; which rail is on is a question for the CPM, and a write to one needs the owner. No supply is
  switched for the sound; the always-on core's own two are [behind an argument](pixel10-aoc.md).
- Their ID. Cirrus's driver prints it and compares it with nothing; `0x35a43` and `0x35a430` are taken.
- Whether bus 18's pads work as set: the stock tree also changes their drive strength and output enable.
- Whether the AoC's pin controller can be reached with nothing running on the AoC. Its subsystem is on from the start in the stock tree.
- What `lga_amp=3` says. "No bit clock at the amplifier's port" is the expected answer and would confirm this page.
- For the first sound: whether the output stage works from the battery with the boost off, and what level these limits give.
- **Whether the amplifiers sound without their test register.** Cirrus's driver writes `0x2084`, behind a key, around turning on and off, and so does
  the Fold's Linux. The write gate here forbids both on purpose. If both amplifiers lock, trip nothing and stay silent, this is the first suspect;
  what those two values do is not public.
- Whether the guard's numbers, made for the S9, suit these speakers. They are strict; the first thing to notice would be thin sound.
- How long the way is from iOS to the speaker. Here it is 50 ms of ring and the audio server's own pieces.

## Sources

The phone's stock device tree, from Google's factory image CP3A.261005.005 (read, not redistributed). Google's kernel modules for the
phone as GrapheneOS mirrors them (`kernel_pixel_6.12` at `5940a3171fc6`, `private/google-modules/`): `amplifiers/cs35l43` and `aoc`
(GPL-2.0), `aoc_ipc` (GPL-2.0 or Apache-2.0), `gsa`, and the pin tables of `pinctrl-lga.c`; the commands' numbers and fields from
`aoc-interface-lga.h` (Apache-2.0). All were read for facts: addresses, field meanings, orders. No code of theirs is here, and no firmware or tuning.

What ran on the Pixel 10 Pro Fold: `omamobile/linux-omamobile` pull request 461 (`lga-aoc-audio.c`, `cs35l43.c`; GPL-2.0), read for facts; no code of
theirs is here.

Read from the phone's own files **by a separate reader**, who described them in words (whoever wrote the drivers has not opened them): the microphones'
level, filter and channel order from `mixer_paths.xml`, and which amplifier plays which slot, from the amplifiers' files.
