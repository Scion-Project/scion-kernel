# Audio routes on the Galaxy S9 (iOS 27)

What iOS 27 needs before it shows and uses each audio route, what the S9's kernel and Scion's HAL plug-in
(`userland/src/audio_plugin.c`, HakiosAudio.driver) give it today, and the plan for the rest. Written on
12 December 2026. The iOS facts come from reading the iOS 27 (24B156) audio server's plug-ins and their log
strings on a Mac. No Apple code is in this repository or quoted here. Each fact below is stated in our own words.

## How iOS 27 builds its routes

Nothing in Darwin plays to a HAL device directly. The virtual audio device (VirtualAudio.plugin, inside
`audiomxd`) turns the devices it knows into *ports*. Its route picker, the Control Centre output menu, the volume
HUD's icon and the "Headphones" label are all ports. It knows a device by its UID:

| HAL device UID | What VirtualAudio makes of it |
|---|---|
| `Speaker` | the built-in speaker port (`pspk`) |
| `Codec` | the codec's ports, below |
| `Hawking` | a mandatory companion input (`phki`) |
| `Actuator` | the haptics actuator (`pact`) |

For the `Codec` device, VirtualAudio decides the following when it takes the device:

| The codec device has... | VirtualAudio makes |
|---|---|
| `kAudioDevicePropertyJackIsConnected` ('jack') in the **output** scope | a **wired headphones** port (`phpw`). Its connected state is that property's value. A change is noticed through the HAL's property listener. |
| 'jack' in the **input** scope (and the device is not a "Muse" one) | a **wired microphone** port (`pmwi`) |
| a mute control on **output element 3** | the **receiver** port (`prec`, "Built-In Receiver"): the earpiece, and a hearing-aid variant of it |
| a mute control on **output element 4** | a second speaker port ("Built-In Speaker") |
| input data sources (`kAudioDevicePropertyDataSources` on the input) | one **built-in microphone** port (`pmbi`) for the built-in sources `imic`, `imi1`, `imi2`, `smic`, `lmic`, `fmic` and `beam`; `emic` (external mic) goes to the wired microphone port |
| no input sources | no built-in microphone ("no builtin mic on codec" in its log) |

The audio server's jack handler listens to 'jack' on the input and output scopes and logs "input connected" and
"output connected". It reads a headphone descriptor ('jdhp') that it can do without, falling back to its
defaults. The headphone port is labelled by quality from an output float property ('SNRc') that the codec may
leave out.

VirtualAudio has no output data sources for "headphones" or "receiver". The physical path under a port is
the driver's choice. On the S9 that means the kernel's, by the jack's state.

The iPhone's own BuiltinAudioPlugin is not used here. It reads its devices from the device tree's
`/product/audio`, which the S9's tree does not have. `audiomxd` logs a `MACH_PORT_NULL` error for that path
and carries on. HakiosAudio.driver stands in for it.

## The route map

| Route | iOS needs | Kernel side today | Plug-in today | Plan |
|---|---|---|---|---|
| Loudspeaker | `Speaker` with an output | ABOX RDMA0 → UAIF1 → both MAX98512s (`abox=8 max98512=3`, default) | yes | — |
| **Wired headphones** | `Codec` output + 'jack' (output scope) | jack read and OUT2 switched (`cs47l93_hp=1`, **off by default**); ABOX moves iOS's samples to UAIF0 → the codec's AIF1 → OUT2 | **PR A**: Codec output + 'jack' on it | test on a phone, then default on |
| Earpiece (receiver) | `Codec` output with a mute control on element 3 | the top amp (0x39, I²S channel 0) is the earpiece, at the receiver level | **PR B**: the mute, the mix to channel 0 alone (`audio_receiver=1`, **off by default**) | test on a phone |
| Built-in mics | `Codec` input + data sources | IN3L (bottom mic) → AIF1TX → UAIF0 → WDMA1 → `/dev/hakios-mic` (`abox_mic=1`, default) | one source, `imic` | **(c)**: below |
| Headset mic | 'jack' (input scope) + an `emic` source | not done (MICD detection, IN1BL) | no | **(d)**: below |
| Bluetooth A2DP | BTAudioHALPlugin (Apple's, on the root) + a paired device | `bt=7`, bluetoothd up | — | below |

## PR A: wired headphones

The work is spread over three places:

- **Kernel** (`drivers/audio/codec/cs47l93/hakios.cs47l93.c`, unchanged in behaviour). With `cs47l93_hp=1` the jack is
  read every 100 ms. A change is taken after three equal reads. Plugged in: ABOX first, then OUT2 is unmuted.
  Pulled out: OUT2 is muted and switched off first, then ABOX gives the sound back to the speakers. Every change
  is told to `/dev/hakios-audio` (`HAKIOS_AUDIO_GET_ROUTE`). The jack's reading, its debounce and the volume cap
  moved to `hakios.cs47l93_jack.h` so that a computer can check them.
- **Gain.** OUT2 starts at **-12 dB** (`0x68`). `cs47l93_hp_vol=` can no longer take it above **-6 dB** (`0x74`,
  the hard cap): a larger value is refused, where 0 dB used to be allowed. iOS's own volume scales the samples
  before that, as does ABOX's software volume. The speaker amplifiers are stopped while the headphones have the
  sound, so their levels are not touched.
- **Plug-in.** Where the kernel answers `HAKIOS_AUDIO_GET_ROUTE` (only with `cs47l93_hp=1`):
  - The `Codec` device gets a stereo output (48 kHz, 16 bits, terminal type headphones). Its 'jack' is in the
    output and global scopes. The input scope gets no 'jack', because a wired microphone port with nothing
    behind it would swallow recordings.
  - The speaker device no longer reports a jack.
  - The half-second watch tells the HAL when the jack changes.
  - Both outputs write to `/dev/hakios-audio`. The codec output's samples reach the kernel only while the
    kernel says, on that very I/O cycle, that the headphones have the sound. Pulled out, the rest is dropped and
    never played from the speaker.
  - The speaker output's samples are dropped only while the headphones have the sound and the codec output is
    being written. Alone, the speaker output plays wherever the kernel sends it, as it does today.
  - The codec device opens the microphone only when its input is read, not whenever it runs.
  - The rules are in `userland/src/hakios_audio_route.h`.
- **Tests.** `tools/audio-route-test.sh`, run by check.yml with sanitizers, covers:
  - the logged jack value (`021a`, nothing plugged in)
  - debounce over every pattern of eight reads
  - the cap
  - which device and scope report a jack
  - a simulated plug-in, play and pull-out session: no headphone samples reach the speakers, the two outputs are
    never mixed, and the only silence falls between pulling out and iOS moving back to the speaker

**Not done in PR A:**

- Headphone impedance detection (Cirrus's HPDET).
- Buttons.
- A separate volume control for the headphones: iOS keeps them in software volume, as it keeps the speaker.
- The click a jack can make going in or out. madera's clamp is not used. The output is muted and off within
  300 ms of the jack leaving.

### Phone test needed (PR A)

Boot arguments: the defaults plus **`cs47l93_hp=1`** (and optionally `cs47l93_hp_vol=0x60` for -16 dB on the first try).

**Silent checks, unattended, no headphones:**

1. The kernel console shows these lines:
   - `cs47l93: the headphones: the jack watched (nothing plugged in now)`
   - `hakios-audio: the jack: nothing plugged in; the sound goes to the speakers`
2. The `audiomxd` stderr shows:
   - `hakios: audio: the codec has an output: the headphones, with the jack's state (empty)`
   - no `asked of object 9 (Codec) ...` lines for 'jack'
3. The `audiomxd` log shows VirtualAudio's "creating a ... wired-headphones port" and **no** "creating a
   wired-microphone port".
4. Settings → Sounds still plays nothing audible (phones stay quiet). With the level meter's dry run
   (`hakios_audio_level.h`) on, the speaker's output is counted as before. The codec's output is never written.
5. USB console `codec r 0x0400 1`: OUTPUT_ENABLES_1 has OUT2 off (bits 2-3 clear).

**Silent checks with headphones plugged in, nothing playing:**

6. Console lines:
   - `cs47l93: the jack: something plugged in`
   - `abox: headphones: iOS's sound to UAIF0`
   - `cs47l93: the headphones: OUT2 on (...), unmuted at -12.0 dB`
7. `audiomxd`:
   - `the jack: plugged in; the kernel sends the sound to the headphones`
   - the jack handler's "output connected" line
   - **no** "input connected"
8. Control Centre's output menu lists Headphones. The volume HUD shows the headphones icon.
9. `codec r 0x0400 1` has bits 2-3 set. `codec r 0x0419 1` and `codec r 0x041D 1` read `0x0068`, unmuted, as
   set.
10. Pull the headphones out:
    - `cs47l93: the headphones: OUT2 muted and off`
    - `the jack: empty`
    - the menu goes back to iPhone
    - no line `abox: 8: iOS plays: starting the amplifiers` until iOS plays again

**Owner-present (makes sound):**

11. Headphones at a low volume, **not in the ears at first**. Play a song at one step of volume, then raise it.
    Listen for sound in the headphones and **none from the loudspeaker**.
12. Pull out while playing. iOS should pause. Any sound from the loudspeaker afterwards comes only after iOS
    resumes on its own.
13. Plug back in while playing. The sound moves to the headphones with no burst at full level. The stderr line
    `the codec stops; N frames for the headphones dropped` should report a small N.

The default can go on once 1-13 pass. Then `cs47l93_hp=1` joins the root's boot arguments.

## PR B: the earpiece

**What iOS needs.** VirtualAudio makes its receiver port from the `Codec` device when the codec has a mute
control (`kAudioDevicePropertyMute`) on **output element 3**. With one on element 4 it makes a speaker port. It
has no output data sources, so the physical output behind a port is the driver's. On an iPhone that output
follows those per-element mutes, which VirtualAudio sets as it routes.

**What the S9 has.** No new hardware path is needed. The top amplifier (MAX98512 at 0x39, the left I²S slot of
UAIF1) *is* the earpiece, and it already runs at the receiver's level (`SPK_GAIN 1`, `AMP_VOL 0x34`). Only the
bottom amplifier (0x3A, the right slot) is raised for the loudspeaker.

**What changes (plug-in only, no kernel ABI).** With the boot argument **`audio_receiver=1`** (read from
`kern.bootargs`, off by default):

- The codec has its output even without a jack.
- The codec has a mute on output element 3. It does **not** have one on element 4, because the loudspeaker is the
  `Speaker` device here. The mute starts muted, and the plug-in logs each change the HAL makes.
- While element 3 is unmuted and the headphones do not have the sound, what iOS plays to the codec goes to the
  kernel as (L+R)/2 on the left slot and **silence on the right**. Only the top amplifier makes sound, at the level
  it already has. No level is raised.
- The speaker output's samples are dropped while the earpiece has the sound and the codec is being written, as
  they are for the headphones.
- The rules are in `hakios_audio_route.h`. `tools/audio-route-test.sh` checks:
  - the mute appears only at codec, output scope, element 3, and only with the switch
  - the mix at every corner value: the right channel stays silent and the result is never louder than the louder
    side
  - the parsing of the switch

Calls do not exist on this build. iOS reaches the receiver when an app's audio session plays without the speaker
override (for example a voice-chat or voice-memo app held to the ear), or through Control Centre if it lists it.

### Phone test needed (PR B)

Boot arguments: the defaults plus **`audio_receiver=1`** (with or without `cs47l93_hp=1`).

**Silent checks, unattended:**

1. `audiomxd` stderr has `the codec has an output: ... the earpiece (audio_receiver=1), muted until the HAL unmutes it`.
2. The `audiomxd` log has VirtualAudio's "creating a receiver port". It has **no** second "creating a speaker
   port" for the codec, and no `asked of object 9 (Codec) ... 'mute'` line for element 3.
3. Playing **digital silence** in an app that uses the receiver (`.playAndRecord`, no speaker override) gives
   `the earpiece is unmuted by the HAL`. That line is the proof VirtualAudio routes by the mute.
4. With the level meter's dry run (`hakios_audio_level.h`) on, the right channel is counted as zero while the
   earpiece is unmuted.

**Owner-present (makes sound):**

5. Phone at the ear, volume low. Play speech in such an app. Expect sound from the earpiece slot only, **nothing
   from the bottom loudspeaker**, at a quiet earpiece level.
6. Switch the app to the speaker. The loudspeaker plays, and `the earpiece is muted by the HAL` appears.

## (c) More built-in microphones (plan)

- Today there is one source, `imic`, the bottom microphone (IN3L). The S9 also has a top microphone (the
  codec's IN4L, per the driver's notes); whether there is a third, and on which input, is to be read off the
  phone.
- iOS beamforms with `imic` + `smic` (+ `fmic`). Exposing more sources needs:
  - the codec's other inputs powered and mixed into AIF1TX2 and AIF1TX3
  - ABOX taking more channels from UAIF0
  - `/dev/hakios-mic` carrying more than one channel
  - the plug-in's input growing to 2-3 channels with more data sources
- A first step that needs no kernel change: an owner-present check of the one mic's level on iOS 27. The night
  recording heard RMS 2, peak 9, which is too quiet to tell whether it works.

## (d) The headset microphone (plan)

- **Kernel:** MICD accessory detection after the jack goes in (MICBIAS on, then MICD's level read, which tells a
  3-pole from a 4-pole plug), IN1BL powered, and the plug-in told (`HAKIOS_AUDIO_GET_ROUTE` grows a `headset`
  flag).
- **Plug-in:** 'jack' in the input scope only while a 4-pole headset is in, with an `emic` data source on the
  codec's input. VirtualAudio then makes the wired microphone port, and the mic follows the route.
- Buttons come after that.

## Bluetooth audio (plan)

- A2DP worked on iOS 16.5 (kernel PR 226) with Apple's BTAudioHALPlugin. The iOS 27 root carries the same
  plug-in (step `92-audio-bt`).
- What is missing is upstream of audio: bluetoothd on iOS 27 has not yet listed or paired a device (its LE scan
  needs vendor commands the BCM4361 does not have: `bt_vsc`, `BT_NO_SCAN_CORE`; `bt_vsc=2` is the next thing to try, BLUETOOTH.md).
- Calls need more: their sound leaves the chip at its own pins, to ABOX, and that route is not written. `bt_sco=1` has the chip send it over
  the serial port instead. What is missing on each phone: [pixel10-bluetooth.md](../pixel10-bluetooth.md), "Sound".
- Once a device pairs, A2DP should need nothing of HakiosAudio.driver: BTAudioHALPlugin makes its own HAL
  device, and VirtualAudio its own port.
- The remaining audio-side check is that the S9's 26 MHz host clock patch (#595) covers BTAudioHALPlugin's
  timing.
