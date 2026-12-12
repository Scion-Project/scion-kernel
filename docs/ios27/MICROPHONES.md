# The Galaxy S9's microphones (iOS 27)

What the one working microphone's "RMS 2" was, what the capture path is, what was changed, and how to check it on
a phone without making a sound. Written on 12 December 2026. The S9's wiring is taken as facts from Samsung's
public kernel source (the device tree and the machine driver of the Exynos 9810) and the public audio
configuration of the phone. No code from them is here.

## The path

| Stage | What it is | Where |
|---|---|---|
| The microphone | a digital (PDM) MEMS microphone at the bottom of the phone, on the codec's DMIC1 pins, fed by MICBIAS1 (1.8 V) through its switch 1A | board |
| IN3L | the codec's third input, digital only (it has no analogue gain). Clock 3.072 MHz, a high-pass filter, a digital volume (`cs47l93_mic_vol`, +8 dB) | `drivers/audio/codec/hakios.cs47l93_mic.h` (the steps), `hakios.cs47l93.c` (the SPI) |
| AIF1TX1 and AIF1TX2 | the codec's I2S, a slave: 2 slots of 16 bits at 48 kHz, IN3L on both | `hakios.cs47l93.c`, step 6 |
| UAIF0, NSRC0, WDMA1 | ABOX, the SoC's audio block, is the I2S master and writes the two slots into a ring in its memory | `drivers/audio/abox/hakios.exynos_abox.c` |
| `/dev/hakios-mic` | the kernel takes the left slot, 40 ms behind the writer, into a mono ring | `hakios.exynos_abox.c` (`live_follow`), `drivers/audio/hakios.audio.c` |
| the `Codec` HAL device | HakiosAudio.driver reads the node and gives iOS one input stream with the data source `imic` | `userland/src/audio_plugin.c` |

## Why the level was "near zero"

It was not a fault. The numbers the phone logged on the night of 9 November (iOS 27, a silent room) are the
microphone's own noise:

| Where it was measured | RMS | Peak | Samples exactly 0 |
|---|---|---|---|
| the kernel, before the mono ring (`abox: mic: iOS stops listening`) | 2 | 9 | 25687 of 143394 (179 in 1000) |
| the HAL plug-in's boundary, a test client | 2.2 | 9 | 24890 of 120000 (207 in 1000) |

Each explanation that was asked for, and what rules it out or in:

| Suspect | Finding |
|---|---|
| A 24-in-32 or 16-bit shift, endianness, sample format | Ruled out. The kernel and the plug-in boundary read the same RMS and peak, so nothing between them shifts. Noise with a Gaussian spread of RMS 2.2 has 0.399 / 2.2 = 181 samples in 1000 at exactly 0; the kernel counted 179. A sample shifted down 8 bits would leave two values (0 and -1) and a peak of 1, not a peak of 9 with the zeroes of noise. And the codec's own tone generator through the same path (3 November, iOS 16.5) read RMS 23170 and peak 32751 of 32768 with no zero: full scale arrives as full scale. |
| The 26 MHz timebase class of fault on the capture clock | Ruled out. The codec's FLL locks to the 26 MHz MCLK (REFDIV 1, N 22, THETA 1114, LAMBDA 1625: 49.152 MHz) and the kernel hears 0.98 s of sound in 1.0 s of its own clock. The codec's 1 kHz tone read as 987 Hz in iOS; a 26 MHz clock taken for 24 MHz (or the reverse) would read 923 or 1083 Hz. |
| Input gain | IN3 is a digital input: there is no PGA. The digital volume is +8 dB, inside the range the phone's Android configuration uses for this microphone (0.5 to 13 dB, most often +10). |
| Microphone bias | MICBIAS1 reads on with its level (1.8 V) and switch 1A on; with it off the input reads exactly 0, not noise (the phone test below shows the difference). |
| Digital clock against analogue selection | IN3's mode is digital with MICBIAS1 as its clock supply, as the phone's device tree has it. |
| High-pass filter | On (the default corner). It removes DC only. |
| Channel mapping | IN3L is sent on both slots; the kernel takes the left one. |

A digital MEMS microphone's own noise is about 1 LSB of 16 bits; +8 dB makes that RMS 2 to 3. On iOS 16.5 the
same path read RMS 1 to 3 in the kernel while iOS's own recording of the same seconds read RMS 58 to 95: iOS adds
about 30 dB in its voice processing. A level meter in an app that reads the raw input shows a silent room as
nearly nothing, which is right.

What was wrong, and is changed here:

| Fault | Change |
|---|---|
| `cs47l93_mic_vol` took anything up to 0xBF (+31.5 dB) | a hard cap of 0x9A (+13 dB, the top of the Android range); a larger value is refused and said |
| Nothing told a live microphone in a silent room from a dead path | every capture's console line is followed by `abox: mic: level:` with RMS in tenths, the share of exact zeroes beside what noise of that RMS has, the zero-crossing rate, the spectral tilt and a verdict: `nothing`, `zeroes`, `floor`, `faint`, `sound` or `clips` (`drivers/audio/hakios.mic_level.h`) |
| MICBIAS1 and IN3L are powered from boot for as long as the phone is on | `abox_mic=5` (bit 2, off by default): the microphone has power only while something records |
| No silent way to prove the path's scale on a phone | the console's `codec tone on` and `codec tone off`: the codec's tone generator into AIF1TX1, nothing audible |

Still open: on iOS 27 the first second of a capture logged "9918 frames skipped as late" once and "reads short".
ABOX has one loop for the speakers and the capture; the amplifiers starting while a recording runs stalls it.
The recording goes on, 0.2 s is lost. Not changed here.

## The switches

| Boot argument | Meaning | Default |
|---|---|---|
| `abox_mic=1` | the microphone is served to iOS (as before) | on with `abox=8` |
| `abox_mic=5` | bit 2: the microphones have power only while a capture is open (about 25 ms of the first second is lost to the bias settling) | off |
| `cs47l93_mic_vol=V` | IN3L's digital volume, 0x80 is 0 dB, 0.5 dB a step, 0x9A at most | 0x90 |
| `abox_mic=3` | bit 1: the top microphone is there for iOS to pick (a second data source, `smic`, "Top"); one channel, the microphone picked | off |
| `abox_mic=11` | bits 1 and 3: the codec's input has two channels, the bottom microphone and the top one | off |

The bits add: `abox_mic=7` is the top microphone to pick with power only in a session.

## The top microphone

The S9 has two built-in microphones, not three: the bottom one (IN3L) and one at the top edge, on the codec's
IN4L, fed by the same MICBIAS1 through its switch B (the device tree's routing; Android's "2nd mic" path). It is
the same kind of digital microphone, so its steps are the bottom one's on its own registers, at +7.5 dB (Android's
value for it) under the same +13 dB cap. It has power only while a capture takes it.

How iOS picks: the codec's input has a data source control. With the switch on it lists `imic` ("Bottom") and
`smic` ("Top"); iOS's pick goes to the kernel (`HAKIOS_MIC_SET_SELECT`, `drivers/audio/hakios.mic_select.h`),
which has the codec send that microphone on the capture's slots. Nothing else moves: the same ring, the same
node. With two channels the codec sends the bottom microphone on the first slot and the top one on the second,
and a read of `/dev/hakios-mic` gives both, interleaved. A kernel that has more than one microphone still gives
one channel of the bottom one until the plug-in asks otherwise, and the plug-in asks only where the kernel says
there is more, so each half alone behaves as before.

Not known until a phone shows it: whether iOS 27's virtual audio device offers the second source to apps, and
what it does with a two-channel codec input (it may want a channel layout the plug-in does not give yet).

## Phone tests

All silent. The statistics are computed in the kernel as the samples pass; no sample is stored, and none leaves
the phone. Do not use the console's `abox rec`: it sends the recording over USB.

1. **The level line (no switch).** Boot as usual. Start any capture in iOS (Voice Memos, record 5 s in a quiet
   room, stop, delete the memo). Expect on the console
   `abox: mic: level: RMS 2.x, zeroes about 180 of 1000 (noise of this RMS has about 180), crossings several thousand Hz, tilt about 2000 of 1000: floor`.
   `zeroes` instead means the microphone has no bias or no clock; `faint` means a path that is alive but not
   noise-like (a shift, a stuck bit).
2. **Scale (console, silent).** While a capture runs: `codec tone on`. Expect `RMS 23170`, `peak 32751`,
   crossings about 1000 Hz, verdict `sound` (the recording itself holds a loud tone: delete it without playing it).
   `codec tone off`.
3. **Bias A/B (console).** While a capture runs: `codec w 0x21c 0x2222` (switch 1A off). Expect the next level
   line to say `zeroes`. `codec w 0x21c 0x2223` restores it.
4. **Gain A/B.** Boot with `cs47l93_mic_vol=0x98` (+12 dB): the floor's RMS rises by about a half (to 3 or 4).
   `cs47l93_mic_vol=0xa0` must be refused on the console (`above the cap`).
5. **Power only in a session.** Boot with `abox_mic=5`. Expect `cs47l93: the microphones: abox_mic=5: off until something records`
   and `on 0x2 -> 0`; at a capture's start `something records: on 0 -> 0x2`, the level line `floor` as in test 1,
   and at its end `nothing records: on 0x2 -> 0`. `codec r 0x218` reads bit 0 clear between captures.
   Safety stop: if a capture hangs or reads `zeroes`, boot without the argument.
6. **The top microphone to pick (`abox_mic=3`).** Expect `abox: mic: abox_mic=3: the top microphone is there for iOS to pick`
   and the plug-in's `the kernel has more microphones for iOS (mask 0x6), 1 channel`. A capture as in test 1 must
   read as before (`floor`, the bottom microphone). Then pick the top one (an app that sets the input's data
   source, or the test client `hal_probe`): expect `hakios: audio: the microphone iOS takes: Top (taken)`,
   `cs47l93: the microphones: something records: on 0x2 -> 0x6, the slots 2 and 2`, and a level line that is
   `floor` again, followed by `the microphones of it: Top`. `zeroes` there means IN4L or switch B is not as
   the device tree says: stop, and read `codec r 0x328 3` and `codec r 0x21c` into the report. After the
   capture: `nothing records: on 0x6 -> 0x2`.
7. **Two channels (`abox_mic=11`).** Expect `two channels (the main one, the top one)`. A capture: both level
   lines `floor`, `the microphones of it: Bottom and Top`. Watch `audiomxd`'s log for how it takes a two-channel
   codec input. Safety stop: if iOS records nothing or garbage, boot with `abox_mic=3` or without the bits.
8. **OWNER-PRESENT: a spoken word.** Record a sentence at arm's length, play it back. Expect `sound`, RMS in the
   hundreds to thousands, no `clips`.
