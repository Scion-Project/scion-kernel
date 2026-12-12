# Hardware video on iOS 27 (the Exynos 9810's MFC)

Status: stage 1 of the port. Code, unit-tested on a computer; **not yet run on a phone**. Off by default (`mfc=` not
given: nothing mapped, read or written). iOS 27 decodes and encodes all video in software, with or without this stage:
stage 1 decodes nothing.

## The parts

| Part | Where | What it does |
|---|---|---|
| The stream reader | `drivers/media/mfc/hakios.mfc_stream.h` (copied into the iOS 27 tree by `profiles/ios-27.copy`) | reads an H.264 or HEVC sequence parameter set (AVCC/HVCC style NALs or Annex B): size, bit depth, chroma format, fields, level, frames held; works out a session's memory and says whether the block takes the stream or software keeps it, and why; plain C, no allocation, bounded on any input |
| The firmware rules | `drivers/media/mfc/hakios.mfc_fw.h` (copied likewise) | where the firmware file comes from (`/firmware/mfc_fw.bin` of the phone's VENDOR partition), the checks on it (size, not blank), the layout of the block's memory, the version register's meaning; plain C |
| Their test | `tools/mfc-stream-test.sh` (CI) | 17 recorded streams against ffmpeg's own reading of them, the iOS 16.5 driver's self-test stream, 40000 generated parameter sets written by an independent bit writer, every prefix and 20000 mutations of each stream, 50000 buffers of noise (under the address and undefined-behaviour sanitizers); the firmware read out of ext4 images made by `mke2fs` (present, absent, too long, too short, blank, not ext4); 25 variants broken on purpose, each of which must fail |
| The recorded streams | `tools/mfc-stream/recorded.h`, made by `tools/mfc-stream-fixtures.sh` | parameter sets of streams encoded from ffmpeg's test pattern by x264 and x265, with the values ffmpeg reads from them. No film, no camera footage, nothing of Apple's or Samsung's |
| The driver | the fork's `bsd/dev/starlte_mfc.c` (`mfc=1`, `2` or `3`) | stage 1: a look, the block powered and its version read, the firmware loaded and its date read |
| The memory | the fork's `bsd/sys/hakios.exynos9810_mem.h` | `EXYNOS9810_MEM_MFC_PA`: 0xCE000000-0xD0000000, 32 MB that XNU is never given (below) |

## What the iOS 16.5 line has

`drivers/media/mfc/hakios.exynos_mfc.c` with the user-space half `userland/src/mfc_decoder.c`:

- Decode only: H.264 (`avc1`) and HEVC (`hvc1`), 8 bits a sample, 4:2:0, up to 4096 a side, into NV12 (video or full
  range). No encoder was ever written.
- Steps: `mfc=1` a look, `2` the block on, `3` the firmware started, `4` a stream decoded at boot and each frame's CRC
  checked against ffmpeg's, `5` `/dev/hakios-mfc` for user space, one client at a time. `mfc_zc=1` decodes straight
  into the client's surfaces; `mfc_irq=1` waits for the interrupt instead of polling; `mfc_int_khz=`/`mfc_mif_khz=` ask
  ACPM for bus rates; `mfc_fw_part=` names the firmware's partition.
- Memory: 128 MB at 0xC4000000 that the UEFI loader keeps out of XNU's memory: firmware 1 MB, the block's context 32 KB,
  per session a 2 MB context, a 6 MB stream buffer, the frames and their motion-vector buffers.
- How iOS finds it: a library in `mediaserverd` registers two VideoToolbox decoders (named as Exynos MFC, not as Apple
  hardware) through VideoToolbox's plug-in registration call and decodes over `/dev/hakios-mfc`. The software decoders
  stay registered behind them, so a stream the block refuses still plays.
- The firmware is Samsung's and is not in any repository. The kernel reads `mfc_fw.bin` from the `fw/` directory of the
  small image if the builder put a copy there, else `/firmware/mfc_fw.bin` straight from the phone's own VENDOR
  partition (`hakios_partition_file`). The device repo records the file's size and hash, never the file.

It is off there by default and its step 5 has no phone record in this repo's notes.

## Why it was not carried to iOS 27

- The iOS 27 kernel is the fork (S-Boot, the Starbite shim, XNU), not the tree `profiles/ios-16.5.copy` builds. The
  driver leans on things the fork does not have: the 128 MB carve-out of the UEFI loader's memory map,
  `hakios_partition_file`, the small image's `fw/` directory, MiniIOSurface in `mediaserverd`.
- On iOS 27 decoding does not happen in `mediaserverd`: it happens in `videocodecd`, reached over XPC by the process
  that asks.
- `GM-CHECKLIST.md` lists `mfc=5` as not in the iOS 27 image.

## How iOS 27 finds a decoder or an encoder

Learnt by reading the 24B156 userland; described here, nothing copied.

- VideoToolbox loads its decoders from a fixed list of plug-in files, each with a registration function it calls once.
  On this build the list holds the software H.264 decoder, the software HEVC decoder, the Apple hardware decoder
  plug-in, the software AV1 decoder, a JPEG one, and entries whose files are not on the device.
- The Apple hardware decoder plug-in registers only if it finds Apple's decoder service (`AppleAVD`) in the registry and
  that service says which codecs it has. The Apple hardware encoder plug-in looks for `AppleAVE2Driver` the same way.
  The Galaxy S9 has neither, so neither registers. **That is today's fallback**: only the software codecs are in the
  list, and a client that sets `RequireHardwareAcceleratedVideoDecoder` is refused while one that sets
  `EnableHardwareAcceleratedVideoDecoder` gets software.
- A decoder may also be registered by code in the process (the plug-in registration call the 16.5 port uses is still
  exported on iOS 27). The port already does this for the camera: `tools/ios27/camera/camera27.c` registers the
  software HEVC encoder in `cameracaptured`.
- Decoding runs in `/usr/libexec/videocodecd`; a few processes hold an entitlement to decode in-process.
- Frames go back as IOSurface-backed pixel buffers. The formats that matter: `420v` and `420f` (NV12, 8 bits, video and
  full range), which are the MFC's native output, and `x420`/`xf20` (10 bits), which this port leaves to software.

The decision: the port does not stand in for `AppleAVD` or `AppleAVE2Driver`. Their user clients are private, large and
Apple's hardware's; a stand-in would claim to be hardware it is not. Stage 2 registers the port's own decoder, named as
the Exynos MFC, inside `videocodecd` (by the `sweetinject=` mechanism the camera and audio libraries use), ahead of the
software decoder for the streams `mfc_stream_verdict()` takes and nothing else.

## The stages

| Stage | Switch | What | State |
|---|---|---|---|
| 1 | `mfc=1`, `2`, `3` | a look; the block on and its version read; the firmware loaded, started and its date read | this change; awaiting a phone |
| 2 | `mfc=5` (name kept from 16.5) | H.264 decode: sessions, `/dev/hakios-mfc`, the decoder in `videocodecd` | not written |
| 3 | the same | HEVC, 8 bits | not written |
| after | a switch of its own | encode (H.264 first), for the camera and screen recording | not written; no 16.5 code to start from |

Each later stage stays off until its phone test passes.

### Stage 1, exactly

`mfc=` absent or 0: `starlte_mfc_init()` returns before mapping anything.

- `mfc=1`, read only. Prints the power domain's and the clocks' state as the boot loader left them, whether any page of
  the window belongs to XNU (it must not), and runs the stream reader on the 16.5 self-test stream.
- `mfc=2`. Three seconds after boot, on a thread: the power domain on if it is off (PMU 0x14064068, the value Samsung's
  kernel writes), the DTZPC restore call (SMC 0x82000410), the clock gate, the bus clock's source, the Q-channels. The
  bus rates are read through ACPM and printed, never requested. The two SysMMUs must be pass-through. Then the block's
  version register is read.
- `mfc=3`. `/firmware/mfc_fw.bin` read from VENDOR (waiting up to a minute for the storage driver), checked, copied to
  the bottom of the window and read back; the block reset and started; the firmware's version register read and printed
  as a date.

Not carried: `mfc_int_khz=` and `mfc_mif_khz=`. A rate request to ACPM moves a rail's voltage; this port does not.

No power-down yet: after `mfc=2` or `3` the domain stays on until the next boot. A step that fails stops the rest and
says so; the firmware's processor is stopped again if it did not answer.

## The firmware

Samsung's, and never committed here or put in an image by this change. The fork reads it from the phone's own VENDOR
partition, read-only, through the UFS driver's partition reader and the ext4 reader the modem's firmware already uses
(`drivers/modem/hakios.ext4ro.h`). That reader had a list of four partition names; VENDOR is added to it. There is no
write path. Fallback, for a phone whose VENDOR is not readable: a file `mfc_fw.bin` the builder places with the other
firmware (`hakios_image_file`), from their own phone.

The file is refused when it is shorter than 64 KB, longer than 1 MB, or one value throughout.

## The memory

`tools/ios27/adt-extra-ram.py` never gives 0xCC000000-0xCFFFFFFF to XNU: the boot loader's panel buffer starts at
0xCC000000 and is 17 MB (1440 x 2960 x 4); the rest was left as a margin. The driver takes the top 32 MB of that
(0xCE000000-0xD0000000), so the port costs iOS no memory. A compile-time check holds the window above the panel buffer
and below the display's carve-out; at boot `mfc=1` checks that no page of it is XNU's.

32 MB is enough for stage 1 (1 MB + 32 KB) and for small streams. It is **not** enough for 1080p with the 16.5 buffer
sizes. From `tools/mfc-stream-test.sh --table` (6 MB stream buffer, 4 MB allowed for the firmware's scratch):

| Stream | A session | In 32 MB | In 128 MB |
|---|---|---|---|
| H.264 176x144 baseline | 12.3 MB | taken | taken |
| H.264 640x360 | 14.9 MB | taken | taken |
| H.264 854x482 | 17.2 MB | taken | taken |
| HEVC 1280x720 | 23.2 MB | taken | taken |
| H.264 1280x720, 9 reference frames | 31.0 MB | does not fit | taken |
| H.264 1920x1080 | 36.6 MB | does not fit | taken |
| HEVC 1920x1080 | 37.2 MB | does not fit | taken |
| H.264 3840x2160 | 109.8 MB | does not fit | taken |
| any 10-bit, 4:2:2 or 4:4:4 stream | — | left to software | left to software |

So stage 2 must do one of: decode into the client's own IOSurfaces (frames then cost the window nothing; the 16.5
`mfc_zc=1` path), shrink the stream buffer, or hold back part of the extra-RAM range above 0xD0000000 when `mfc=5` is
on the line. That choice is stage 2's and is not made here.

## Phone test, stage 1

Silent: no sound, no vibration, no light, nothing on screen. The usual test line (with `sweetwdog=60`) plus the
argument; the console over the UART.

1. No `mfc=`: no line starting `STARLTE MFC:`.
2. `mfc=1`. Expect
   - `STARLTE MFC: 1 (as found): pd-mfc config ..., status ...` and the clock words;
   - `STARLTE MFC: 1: the window 0xce000000-0xd0000000 (32 MB): no page of it is XNU's`;
   - `STARLTE MFC: 1: the stream reader: 176x144, profile 66, level 12, holds 1 frame: taken ...`.
3. `mfc=2`. Also expect the domain line (`the domain on; SMC 0x82000410 ... returned 0`, or `was on already`), the two
   SysMMU lines, `2: the block: version ...`, and `mfc=2 done`.
4. `mfc=3`. Also expect `3: /firmware/mfc_fw.bin of VENDOR (...): N bytes in R reads, CRC-32 ...`,
   `3: mfc_fw.bin, N bytes, at 0xce000000; its context at 0xce100000`,
   `3: the firmware runs: its date YY-MM-DD (kind X) ...` and
   `mfc=3 done; nothing is decoded by this stage: video stays in software`.

To record at each step: the lines above in full; the SoC temperature before and two minutes after; that the display,
touch and Wi-Fi behave as on the same line without `mfc=`.

Safety stop: a panic, an SError, a hang the watchdog catches, or `A STEP FAILED, THE BLOCK IS LEFT ALONE`: record the
console and boot without `mfc=`. Do not go to the next step after a failed one. Nothing persists across a boot.

What is not known until this runs: whether the domain is on at XNU's entry on this boot path; the block's version
word; the firmware's date on the test phones; whether their VENDOR partitions are ext4 the reader can read and hold the
file; whether the window reads back what is written.

## Phone test, later stages (the plan)

Silent as well: the clip has no audio track and nothing is played to the screen.

- Clips: `tools/mfc-test-clips.sh`, already here from the 16.5 line (ffmpeg's test pattern and colour bars; 640x480,
  854x482, 720p, 1080p and 4K; H.264 and, for stage 3, HEVC; interlaced and 10-bit ones that must go to software; a
  few seconds each, no audio), with a list of each clip's frame CRCs as ffmpeg decodes it.
- A command-line tool on the phone (the 16.5 line's `userland/src/mfc_vt.m`, rebuilt for iOS 27) decodes each clip
  twice through VideoToolbox, once with hardware decoding refused and once required, to NV12 surfaces, and prints a
  CRC-32 of each frame (visible area only). The two lists must be equal frame for frame, and equal to the list made on
  the computer.
- Load: the tool's and `videocodecd`'s CPU time for each run, and the frames decoded a second with no pacing.
- Heat: the SoC temperature before, at the end of a five-minute loop of the 1080p clip, and two minutes after, for
  both runs. The thermal limits are not touched.
- Stop: any frame differing, a decode error the software path does not give, or a temperature above the software
  run's: back to `mfc=` absent.

Playing a clip in an app, with sound, is for the owner to do afterwards and is not part of these tests.

## What is not here

- Any decode on iOS 27. Any encode on either line.
- 10-bit, 4:2:2, 4:4:4, VP9, AV1: software.
- Protected (DRM) playback: not attempted, and not planned.
- The interrupt (SPI 356): stage 1 polls.
