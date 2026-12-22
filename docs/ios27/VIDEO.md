# Hardware video on iOS 27 (the Exynos 9810's MFC)

Status (20 Dec 2026): **H.264 and HEVC (8 bits, Main) decode ran right on phone 2 on 20 Dec 2026**, straight through
the device and through VideoToolbox, up to 1920x1080 with B-frames and open GOPs, every frame's CRC ffmpeg's, with the
driver as it is now: one switch, the block started when a client first opens it (the record is below, with the fault
that run found and its fix). HEVC at 1080p costs `videocodecd` a quarter of the software decoder's processor time;
H.264 a seventh (13 Dec). Encode: not written; the design and what is missing are in "Encode" below.

Off by default: no root has the decoder library unless it was built with `ENABLE_VIDEO_MFC=1`, and without it the
kernel maps, reads and writes nothing of the block. iOS 27 then decodes and encodes all video in software, as before.
It stays off by default for one open fault: frames that were put on the screen are not given back ("A film in a
player", below).

The Pixel 10's codec is another block: [VIDEO-LGA.md](VIDEO-LGA.md). Both are written to one interface,
`drivers/media/codec/hakios.vcodec.h`.

## Which codecs

"All codecs" is three questions: what the block can do, what iOS 27 would hand to a decoder registered in
`videocodecd`, and what of that this port has.

| Codec | The block (MFC v10) | iOS 27 would route it to a registered decoder | This port |
|---|---|---|---|
| H.264 (`avc1`), 8-bit 4:2:0, frames | decodes | yes: films, HLS, FaceTime, the camera roll | **done; ran on a phone** (to 1080p) |
| HEVC (`hvc1`), Main, 8-bit 4:2:0 | decodes | yes: the same clients | **done; ran on a phone** (to 1080p) |
| HEVC Main 10 (10 bits; HDR, Dolby Vision's base layer) | decodes, into 10-bit frames | yes | **not done**: software. Needs the firmware's 10-bit frame format and options, which nothing in this tree has run, and `x420` frames from the surfaces' driver |
| H.264 or HEVC in fields; 4:2:2; 4:4:4 | fields: yes; the others: no | yes | software (fields: no phone has decoded them; the reader says "fields may follow") |
| 4K (either codec) | decodes | yes | software: the session or its frames do not fit ("The memory") |
| HEVC with alpha, MV-HEVC (spatial video) | no (one Main layer) | yes | software; the reader leaves a second layer alone |
| `hev1` (parameter sets in the stream) | decodes | yes | software: not registered; the session is sized once from the format's parameter sets |
| VP9 | decodes (the 16.5 driver has the firmware's number for it, 18, and never used it) | **no**: iOS has no VP9 path through `videocodecd` that a film reaches; WebKit decodes VP8, VP9 and AV1 with its own software inside the web process | not done, and nothing would use it. A reader for VP9's headers would be needed first |
| MPEG-4 part 2, H.263, MPEG-2, VC-1, VP8 | decodes (Samsung's public driver lists them; none of their firmware numbers is in this tree) | hardly: old `.mp4`/`.3gp` files at most | not done |
| AV1 | **no**: the hardware does not have it | — | impossible on this block; software |
| Protected (DRM) playback | — | — | not attempted, and not planned |
| Encode: H.264, HEVC (also VP8, VP9, MPEG-4 by Samsung's driver) | encodes | yes: the camera, screen recording, AirPlay, HEIC | **not written**: "Encode", below |

So on iOS 27 "all codecs" comes to H.264 and HEVC, which is every stream iOS itself plays through VideoToolbox, less
10-bit. This change does 8-bit HEVC and leaves 10-bit as the one gap that matters (an iPhone's HDR film is Main 10).

## The switch

One, and it is the root's: **`ENABLE_VIDEO_MFC=1`** when the root is built (`tools/ios27/fullroot/steps.d/95-video.sh`).
The step puts the decoder library on the root and records it; `tools/ios27/s9/make-boot-image.sh --inject-record`
then writes `/usr/lib/mfc27.dylib,videocodecd` into the boot line's `sweetinject=`; and the kernel switches the block's
driver on exactly when the line inserts that library (`hakios_mfc_wanted()`, the fork's `osfmk/vm/vm_resident.c`).
With it come `/dev/hakios-mfc`, the frames' pool (56 MB below 4 GB, taken at boot) and `lowmem` (memory below 4 GB from
the VM). Nothing on the line has to agree with the root.

What it costs on the line: the library's entry in `sweetinject=` is 33 bytes of the loader's 607 (the two arguments
it replaces, `lowmem=1 mfc=5`, were 16 more). The test phones' lines are within a few bytes of that limit today, so
an image for them has to give up something else, and `make-boot-image.sh` refuses a line that is too long before
anything is written.

The boot line can overrule it, for a test: `mfc=0` keeps the kernel's side off (the library then registers nothing);
`mfc=1` turns it on for a root without the library (the test tool alone). `lowmem=0` keeps `lowmem` off whatever else
is asked.

| Line | Root built with `ENABLE_VIDEO_MFC=1` | Root without |
|---|---|---|
| no `mfc=` | **on** | off |
| `mfc=1` | on | on: the device, no decoder in `videocodecd` (`mfc27test direct` only) |
| `mfc=0` | off: software | off |

What became of `mfc=1` to `5`: until 20 Dec 2026 `mfc=` was a ladder of five bring-up steps (1 a look, 2 the block
on, 3 the firmware, 4 the self-test, 5 the device), and `lowmem=1` had to be given beside it. The steps are now the
driver's own states (below) and a sysctl. Any `mfc=` but 0 means on, so a line that still says `lowmem=1 mfc=5` does
what it did; a line that says `mfc=1` to `4` now turns everything on, where it used to stop early. No default or
recorded line of this line of work carries `mfc=`. The iOS 16.5 driver keeps its own ladder: its default line there
is `mfc=5 mfc_irq=1`, and nothing of it could be run here.

## The parts

| Part | Where | What it does |
|---|---|---|
| The stream reader | `drivers/media/mfc/hakios.mfc_stream.h` (copied into the iOS 27 tree by `profiles/ios-27.copy`) | reads an H.264 or HEVC sequence parameter set (AVCC/HVCC style NALs or Annex B): size, bit depth, chroma format, fields, level, frames held; works out a session's memory and says whether the block takes the stream or software keeps it, and why; plain C, no allocation, bounded on any input |
| The firmware rules | `drivers/media/mfc/hakios.mfc_fw.h` (copied likewise) | where the firmware file comes from (`/firmware/mfc_fw.bin` of the phone's VENDOR partition), the checks on it (size, not blank), the layout of the block's memory, the version register's meaning; plain C |
| Their test | `tools/mfc-stream-test.sh` (CI) | 17 recorded streams against ffmpeg's own reading of them, the iOS 16.5 driver's self-test stream, 40000 generated parameter sets written by an independent bit writer, every prefix and 20000 mutations of each stream, 50000 buffers of noise (under the address and undefined-behaviour sanitizers); the firmware read out of ext4 images made by `mke2fs` (present, absent, too long, too short, blank, not ext4); the self-test streams' tables against their bytes; sync frames and the RASL gate by every NAL type and over streams with seeks; 52 variants broken on purpose, each of which must fail |
| The recorded streams | `tools/mfc-stream/recorded.h`, made by `tools/mfc-stream-fixtures.sh` | parameter sets of streams encoded from ffmpeg's test pattern by x264 and x265, with the values ffmpeg reads from them. No film, no camera footage, nothing of Apple's or Samsung's |
| The driver | the fork's `bsd/dev/starlte_mfc.c` | at boot a look that writes nothing; at the device's first open the block powered and its version read, the firmware loaded, started and its date read |
| The session | `drivers/media/mfc/hakios.mfc_session.h` (copied likewise) | one decode session (H.264 or HEVC) with the firmware: the instance, the header, the buffers, an access unit into a frame, the drain, the close; what is checked of the firmware's answers; which frames are damaged and never shown; when the block is dead. Plain C over four callbacks (register read and write, wait for an answer, clear memory) |
| Its test | `tools/mfc-session-test.sh` (CI) | the session against a model of the firmware written from the documented command protocol (there is no recording of a decode to replay: see "What is not known"), over made-up streams with sync frames, references, display order unlike decode order, every kind of error, and a client that holds frames as the library does, for H.264 and for HEVC (its codec number, rows and motion-vector buffers); 61 variants broken on purpose, each of which must fail |
| The device | `drivers/media/mfc/hakios.mfc_dev.h` | `/dev/hakios-mfc`: four ioctls (open a session for a header, would this surface do, decode one access unit into this surface, close) |
| The decoder | the fork's `bsd/dev/starlte_mfc_dec.c` | the device; each codec's self-test before its first session (a six-frame stream decoded twice, each frame's CRC against ffmpeg's); `kern.hakios.mfc`, `kern.hakios.mfc_start` |
| The self-test's streams | `drivers/media/mfc/hakios.mfc_selftest.h` with `hakios.exynos_mfc_test.h` (H.264) and `hakios.mfc_hevc_test.h` (HEVC) | six frames of 176x144 each, ffmpeg's test pattern through x264 and x265, with their access units' offsets and each frame's CRC; one copy for the 16.5 driver, the fork's and the host test. Made by `tools/mfc-selftest-stream.py` |
| Access units | `drivers/media/mfc/hakios.mfc_nal.h` | which access unit is a sync frame (H.264 IDR; HEVC IDR, BLA, CRA), and which HEVC RASL pictures are dropped after a session starts at a CRA or BLA picture; for the library and the test tool, host-tested |
| The frames | the fork's `iokit/Kernel/arm/SweetSurface.cpp` | with the switch on, a two-plane IOSurface made with the property `HakiosMFCFrame` gets memory in one piece below 4 GB, which the block can write to (192 MB of such surfaces at most; past that, or when no such memory is to be had, an ordinary surface, which the device refuses) |
| The library | `tools/ios27/video/mfc27.c` -> `/usr/lib/mfc27.dylib`, inserted into `videocodecd` (`tools/ios27/fullroot/steps.d/95-video.sh`, `ENABLE_VIDEO_MFC=1`) | registers one more H.264 decoder and one more HEVC decoder with VideoToolbox, under their own names, in front of the software decoders; refuses at the start of a session whatever the hardware cannot do |
| The phone test's tool | `tools/ios27/video/mfc27test.m` -> `/usr/local/bin/mfc27test` | a clip decoded by hardware, by software, or straight through the device; every frame's CRC against ffmpeg's; processor time and SoC temperature |
| The memory | the fork's `bsd/sys/hakios.exynos9810_mem.h` | `EXYNOS9810_MEM_MFC_PA`: 0xCE000000-0xD0000000, 32 MB that XNU is never given (below) |

## What the iOS 16.5 line has

`drivers/media/mfc/hakios.exynos_mfc.c` with the user-space half `userland/src/mfc_decoder.c`:

- Decode only: H.264 (`avc1`) and HEVC (`hvc1`), 8 bits a sample, 4:2:0, up to 4096 a side, into NV12 (video or full
  range). No encoder is in this repository: a contributor's Note9 branch has one, and its interface is on the 16.5
  fork ("Encode", below).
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
- `GM-CHECKLIST.md` lists hardware video as not in the iOS 27 image.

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
Apple's hardware's; a stand-in would claim to be hardware it is not. The port registers its own decoders, named as
the Exynos MFC, inside `videocodecd` (by the `sweetinject=` mechanism the camera and audio libraries use), ahead of the
software decoders for the streams `mfc_stream_verdict()` takes and nothing else.

## The driver, exactly

There are no stages on the boot line any more. What used to be `mfc=1` to `5` is what the driver does on its own,
in this order, and each step is a state `sysctl kern.hakios.mfc` names.

**At boot, with the switch on** (`starlte_mfc_init`): the power domain's and the clocks' registers are mapped and
printed as the boot chain left them; the window is checked to hold no page of XNU's; the stream reader is run on
the two self-test streams' headers (the kernel's build of it must say what the host test's says); and
`/dev/hakios-mfc` is made. **No register of anything is written.** A phone that never plays a video never powers the
block. The surfaces' driver takes the frames' pool at its own start ("The memory").

**At the device's first open** (`starlte_mfc_start`, once a boot, under the driver's lock; about a second):

- the power domain on if it is off (PMU 0x14064068, the value Samsung's kernel writes), the DTZPC restore call (SMC
  0x82000410), the clock gate, the bus clock's source, the Q-channels. The bus rates are read through ACPM and
  printed, never requested. The two SysMMUs must be pass-through. The block's version register is read;
- `/firmware/mfc_fw.bin` read from VENDOR (waiting up to a minute for the storage driver), checked, copied to the
  bottom of the window and read back; the block reset and started; the firmware's date read;
- the H.264 self-test: the six-frame stream decoded twice and each frame's CRC-32 compared with what ffmpeg decodes:
  once with the frames in the block's own window, once with the frames in XNU's memory (one piece each, below 4 GB),
  which is where an app's frames are.

A step that fails ends it: the firmware's processor is stopped again if it had been started, the open is `ENXIO`, so
is every later one until the next boot, and the library leaves video to software. (No memory for the test's frames is
not a failure of the block: that open is `ENXIO` and the next one runs the test again.)

**Before the first HEVC session**: the same test with the HEVC stream, once. If it is wrong, HEVC sessions are refused
(`EINVAL`, software) and H.264 goes on; HEVC cannot take H.264 down with it unless the block stops answering.

**Without a client**: `sysctl -w kern.hakios.mfc_start=1` (root) does all of the above at once, both codecs, and
returns 0 when all of it is right. It is how a phone test sees the block before any library is on the root.

    $ sysctl kern.hakios.mfc
    kern.hakios.mfc: switch on; ready; H.264 right, HEVC right; client none

Not carried from 16.5: `mfc_int_khz=` and `mfc_mif_khz=` (a rate request to ACPM moves a rail's voltage; this port
does not), frames copied out of the window (`mfc_zc=0`), the interrupt (`mfc_irq=1`; answers are polled), the HEIF
path. No power-down yet: once switched on, the domain stays on until the next boot.

With the library in `videocodecd`, VideoToolbox has two more decoders: "H.264 (Exynos MFC)"
(`org.scion.videodecoder.avc.exynos-mfc`) for `avc1` and "HEVC (Exynos MFC)" (`org.scion.videodecoder.hevc.exynos-mfc`)
for `hvc1`, marked hardware accelerated, which is what VideoToolbox orders its candidates by. They do not take the name
of Apple's hardware decoder, and the software decoders stay registered behind them.

**Take it, or leave it to software, before the first frame.** When a session starts the library hands the stream's
parameter sets to the kernel, whose reader (`hakios.mfc_stream.h`) gives a verdict. The session is refused, and
VideoToolbox goes on to its next candidate, the software decoder, when:

- the device is not there (the switch is off), the block could not be started or failed its self-test, it has its one
  client, or the block is dead;
- the reader leaves the stream: more than 8 bits, not 4:2:0, fields may follow, a crop at the top or left, a second
  layer (HEVC with alpha, MV-HEVC), a session
  that does not fit the window (4K), frames that would take more than 128 MB of XNU's memory;
- the firmware reads the header differently from the reader (size, crop), or asks for buffers that make no sense;
- a frame of the session's pixel-buffer pool is not one the block can write to: not made with the property, its memory
  not in one piece below 4 GB, its rows not the firmware's length. The last is a real limit today: the block's rows
  are the width rounded up to 16 and the fork's IOSurface rows are rounded up to 64, so widths such as 720, 480 and 854
  go to software (1920, 1280, 1088, 640 and 320 do not).

**After the first frame** there is no going back within a session, so what can only happen then never shows a broken
picture instead: an access unit the firmware refuses, a decode it flags (a warning counts), an access unit too large for
the stream buffer, a frame flagged when shown: that frame and every frame decoded after it are marked damaged until the
next sync frame decodes clean, and a damaged frame is given to VideoToolbox as dropped, with no picture. A frame shown
from memory that is not the session's ends the session. No answer in two seconds, or an answer the protocol does not
have, and the block is "dead": its processor stopped, the surfaces it had kept for good (nothing says it stopped
writing), every later session refused until the next boot, so video goes back to software.

**Whose memory the block writes.** The SysMMUs pass addresses through, as on the 16.5 line, so the block can write
anywhere below 4 GB that it is told to, or that a firmware bug sends it. What stands between a hostile stream and XNU's
memory is: the reader refusing what the session was not sized for; the session checking the firmware's own numbers
against the reader's; every frame's address coming from a surface the kernel looked up itself, checked (planes inside
the surface, large enough for the firmware's stated plane sizes, one piece) and holds for as long as the block may use
it; and Samsung's firmware. Page tables are not among them. Programming the SysMMUs to map only the window and the
session's frames is the next hardening step and is not done; it is one of the two reasons the switch is off by default.

**Frames come out in decode order.** VideoToolbox asks a decoder for its frames in the order they are decoded and puts
them in display order itself; a player asks the decoder to finish its delayed frames as soon as the first picture is
in. The firmware's default is the other way: it holds each picture until the stream's reorder depth has passed, and
"finish" means the end-of-stream drain, after which nothing more decodes. A session opened by the device therefore
sets the firmware's display-delay option with a delay of 0 before the header (`mfc_session_decode_order`; the kernel's
self-test keeps the default and its six CRCs), so each access unit's picture is shown by its own decode call, the
library has nothing waiting, and "finish delayed frames" is a no-op. Without it a player got one frame and 59 dropped.

**HEVC: where a stream may be joined.** An H.264 session starts at an IDR picture and nowhere else. HEVC has three
kinds of sync frame: IDR, and CRA and BLA, which may be followed by leading pictures shown before them. Of those the
RASL ones lean on pictures from before the sync frame; when decoding starts there (a session's first picture, a
seek, the first sync frame after an error) they cannot be decoded right, and the standard has a decoder drop them.
x265 writes such streams by default (open GOPs). VideoToolbox does not tell a decoder that a player has sought: the
next sample is a sync frame from elsewhere in the film. So the library keeps a small gate
(`drivers/media/mfc/hakios.mfc_nal.h`, host-tested): it knows a start, an error, and a seek (a sync frame whose time
is not just after the latest time seen), and gives VideoToolbox those RASL pictures back as dropped without the block
seeing them. Without it the firmware would decode them from the wrong pictures, flag them, and the session would
drop everything to the next sync frame.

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
and below the display's carve-out; at boot the driver checks that no page of it is XNU's.

32 MB is enough for the firmware (1 MB + 32 KB) and for small streams. It is **not** enough for 1080p with the 16.5 buffer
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

The port takes the way that reserves no more RAM: the block decodes straight into the client's own IOSurfaces (the
16.5 `mfc_zc=1` path, now the only one), and the stream buffer is sized to the stream (a raw picture's bytes, which no
access unit of a conforming stream exceeds, 256 KB at least) instead of 6 MB. The window then holds only the firmware,
its contexts, the stream buffer, the firmware's scratch and its motion-vector buffers. The second table of
`tools/mfc-stream-test.sh --table` (30.97 MB of the window are a session's):

| Stream | Of the window | Stream buffer | Frames (XNU's memory) | Verdict |
|---|---|---|---|---|
| H.264 176x144 baseline | 6.3 MB | 0.2 MB | 0.7 MB | taken |
| H.264 640x360 | 6.8 MB | 0.3 MB | 5.4 MB | taken |
| H.264 1280x720, 9 reference frames | 10.0 MB | 1.3 MB | 27.2 MB | taken |
| **H.264 1920x1080 high** | **12.5 MB** | 3.0 MB | 45.5 MB | **taken** |
| H.264 1920x1080, fields | 12.5 MB | 3.0 MB | 45.5 MB | left: fields may follow (no phone run has decoded them) |
| H.264 3840x2160 | 31.8 MB | 11.9 MB | 179.8 MB | left: does not fit the window |
| **HEVC 1920x1080** | 10.0 MB | 3.0 MB | 48.5 MB | taken |
| HEVC 3840x2160 | 21.9 MB | 11.9 MB | 191.0 MB | left: frames over 128 MB |
| any 10-bit, 4:2:2 or 4:4:4 stream | | | | left to software |

So H.264 1080p fits with 18 MB to spare, and 4K does not: H.264 4K misses the window by under a megabyte and its
frames alone are 180 MB; HEVC 4K fits the window but not the frames' allowance. 4K stays in software until either the
window grows (RAM held back from XNU) or the allowance does, and neither is proposed here.

The frames are XNU's ordinary memory, taken only while a session is open and given back when it ends: 128 MB at most for
one session's frames by the reader's verdict, 192 MB at most for all such surfaces (the pool keeps a few more than the
block holds). They must each be one piece below 4 GB; on a system whose free memory is in small pieces the allocation
fails, the surface comes out ordinary, the device refuses it and the stream goes to software.

### Where memory below 4 GB comes from: `lowmem`

Measured on phone 2 (12 Dec 2026, the decoder's first run): the first pass of the self-test decoded 6 of 6 frames right with
the frames in the window, and the second stopped at "no piece of 45056 bytes below 4 GB for frame 0". A diagnostic
kernel showed why. The kernel's RAM window, and so the VM's page array, starts at 0x880000000; all RAM below 4 GB is
the extra RAM, pages beside the array, and XNU's contiguous allocator walks the array only. So IOKit gave nothing in
one piece below 4 GB, ever. (It also gave one-page and not-contiguous buffers above their 32-bit mask without a word;
that is fixed for every caller in the fork, see `drivers/core/hakios.lowmem.h`.)

Four ways to get frames the block can address were weighed:

| Way | For | Against |
|---|---|---|
| The VM's own RAM below 4 GB, in one piece per frame (`lowmem`) | what the decoder was written for: nothing copied, no RAM held back, 1.9 GB to find pieces in | the allocator has to learn to walk the extra RAM; a piece may need used pages moved |
| A second carve-out for frames | simple, always there | 45 MB (1080p) to 192 MB taken from iOS for good, used only while a video plays |
| Decode into the window, copy each frame out | no allocator change | the window (31 MB for a session) cannot hold 1080p's frames (45 MB) beside the session; and a copy of every frame is the CPU time and heat the block is there to save |
| The block's SysMMUs (any page, mapped for the block) | lifts the limit, and is the hardening step named above | a bring-up of its own: page tables, faults, the firmware's own mappings; the first phone run read the SysMMUs as version 0 with CTRL 0x4 |

Taken: the first, with a pool. The fork's `vm_page_find_contiguous()` walks the extra RAM when the caller's ceiling
is below the page array, behind **`lowmem`**: off by default, on with `lowmem=1`, and on with the video switch
unless the line says `lowmem=0` (the block's frames are such memory, so its switch brings it; a line no longer has to
carry both). With it off IOKit gives nothing below 4 GB and says so, the self-test's second pass reports no memory, no
frame can be made for the block, and video stays in software.

**The frames' pool.** Phone 2, 13 Dec 2026, `lowmem=1`: at boot the VM gave the self-test's frames below 4 GB and the
self-test passed both ways; four minutes after boot 1 MB in one piece below 4 GB was had, 2 MB and 4 MB were not
(141935 of 738916 pages wired, spread over the whole low bank; the allocator scanned all 359907 low pages and could
move nothing). A 1920x1088 frame is 3.1 MB in one piece, asked for when a video starts. So with the switch on the surfaces'
driver takes 16 pieces of 3.5 MB (56 MB) below 4 GB when it starts, early in boot, and keeps them: a frame that fits a
piece gets the lowest free one, zeroed, and gives it back when its surface goes (`hakios.mfc_session.h`, `mfc_pool_*`;
a piece that comes back still mapped by somebody leaves the pool). A larger frame (4K) is asked of the VM there and
then and will usually not be had: that video stays in software. The pool is the price of the switch and is not taken
without it; it is the carve-out's cost only while the switch is on, and with no change to the loader or the device
tree. The SysMMUs remain the next step: they would make the frames' addresses the block's own, stop the block from
writing anywhere else, and give the pool's RAM back.

**The self-test's own frames** are small (45 KB each) and are asked of the VM when the device is first opened, which
is now minutes or hours after boot instead of three seconds. On 13 Dec, four minutes after boot, 1 MB in one piece was
still to be had, so 45 KB should be; if it is not, that open fails with "no memory for the test's frames", nothing is
concluded about the block, and the next open tries again. Not seen on a phone yet.

## Encode: the design, and what is missing

Not written, on either line of this repository. What exists:

- the hardware: the block encodes H.264 and HEVC (Samsung's public driver);
- an interface, on the 16.5 fork only (`bsd/sys/hakios.mfc.h`, xnu #177, a contributor's Note9 work): a second device
  `/dev/hakios-mfcenc`; `HAKIOS_MFC_ENC_OPEN` with size, rate, bitrate, GOP, profile and level gives back the parameter
  sets; `HAKIOS_MFC_ENC_FRAME` with one picture's NV12 planes gives back its access unit; no B frames, one in, one out.
  The driver behind it is in that contributor's own tree and has not been proposed here; nothing of it has run on
  an S9 in this project's record;
- iOS 27's side: a software HEVC encoder is already registered for HEIC (`HEVC-ENCODE.md`), and VideoToolbox has its
  own software H.264 encoder. So nothing is broken for want of the block; what it would buy is processor time and
  heat while recording (the camera's films, screen recording, AirPlay), as decode did (a seventh).

Why it is not in this change: the decoder is trusted because its session logic runs on a computer against a model of
the firmware's protocol, with 61 variants broken on purpose, before a phone sees it. For the encoder this tree has
**none of the facts** such a model is written from: the encoder's commands and registers (its sequence header, its
frame start and the stream-size answer, rate control's fields, the reference buffers it wants and how they are
sized), and no decode-side fact carries over. Writing them from memory, with a test written from the same memory,
would test nothing. So, in order:

1. **The facts.** Read from Samsung's public driver and the contributor's 16.5 code, as was done for decode before its first line of driver:
   registers, commands, answers, buffer sizes. Written down in a header (`hakios.mfc_enc.h`) as facts, nothing copied.
2. **The session, on a computer.** `mfc_enc_session` beside `hakios.mfc_session.h`, over the same four callbacks: open
   an instance, set the parameters, read the header out, one picture in and one access unit out, close. A model of the
   firmware and a test of its own (as `tools/mfc-session-test.sh` is for decode) with the decoder's rules: every answer checked, a stream that
   overruns its buffer refused, a dead block stopped, each rule broken on purpose once. What comes out is then decoded
   by ffmpeg in the test on a phone, since a model does not make pictures.
3. **The kernel.** One block, two users: the decoder's lock becomes the block's, and an encode and a decode take turns
   by instance (the firmware has instances for this; that they can interleave on this firmware is a thing to find out,
   not to assume). Input is the client's IOSurface, checked as the decoder checks its output: one piece below 4 GB,
   rows of the firmware's alignment, planes large enough. The camera's and the screen's surfaces are not such memory
   today, so the first version copies each picture into a frame of the pool, and says what that costs. Output is a
   kernel buffer copied out.
4. **User space.** Encoders registered beside the decoders in the same library, with their own IDs
   (`org.scion.videoencoder.avc.exynos-mfc`, `.hevc.`), marked hardware; everything they cannot do refused at the
   session's start, so VideoToolbox goes on to the software encoder. The camera encodes in `cameracaptured`, not
   `videocodecd`: the library would be inserted there as well.
5. **Its own self-test and phone test**, as decode has: a test pattern encoded at the first open, decoded by the block
   itself, compared within a PSNR bound; then the probe of `HEVC-ENCODE.md` with timings against the software encoders.

It would ride the same one switch. The risks to settle first: an encode must not stall a film's decode; and the pool's
frames are already too few ("A film in a player").

## Phone test

Everything here is silent: the clips have no audio track, nothing is played or drawn; no sound, vibration or light.
The console over the UART. Each step's boot line is the usual test line (`tools/ios27/cmdline/starlte-rc.txt`, which
has `sweetfb_align=1`) plus `sweetwdog=60` and what the step names; nothing else. A kernel with this change (the
fork's `mfc/ios27-codecs`), and from step 4 a root built with `ENABLE_VIDEO_MFC=1` and a boot image made with that
root's record (`make-boot-image.sh --inject-record`).

**Not run on a phone as written** (20 Dec 2026: both test phones had used the day's three BOOT flashes). The H.264
half of steps 3 to 6 is what passed on 13 Dec under the old boot line; the record is the next section.

Clips: `tools/mfc-test-clips.sh DIR` on a computer (ffmpeg's test pattern and colour bars, no audio, a few seconds
each, with each clip's frame CRCs as ffmpeg decodes it in `NAME.crc`), copied to the phone. The tools that use
VideoToolbox are run as launchd jobs, not from the dev shell ("Run the tools as launchd jobs", below).

**1. Off.** The usual line, any root without the library. Expect no line starting `STARLTE MFC:` and no
`SWEET SURF: video codec:` line; `sysctl kern.hakios.mfc` says `switch off; ...`; `sysctl kern.hakios.lowmem` starts
`lowmem=0`. Also the usual line plus `mfc=0` with the library's root: the same, and
`SCIONMFC[pid]: in videocodecd: the kernel's video codec block is off (no /dev/hakios-mfc): nothing registered, ...`.

**2. On, at boot: nothing is written.** The usual line plus **`mfc=1`**, any root. Expect, in this order:

    SWEET SURF: video codec: the frames' pool: 16 of 16 pieces of 3584 KB below 4 GB (the first at 0x...)
    STARLTE MFC: as found: pd-mfc config 0x..., status 0x... (0xf: on); CMU_TOP CLKCMU_MFC_BUS mux ...
    STARLTE MFC: the window 0xce000000-0xd0000000 (32 MB): no page of it is XNU's
    STARLTE MFC: the stream reader, H.264: 176x144, profile 66, level 12, holds 1: taken (...)
    STARLTE MFC: the stream reader, HEVC: 176x144, profile 1, level N, holds N: taken (...)
    STARLTE MFC: /dev/hakios-mfc is there; the block is switched on, its firmware started and tested when it is first opened

(the pool's line may come before or after the others) and **no** `STARLTE MFC: power:` or `firmware:` line. `sysctl kern.hakios.mfc`:
`switch on; off (not opened yet); H.264 not tested, HEVC not tested; client none`. `sysctl kern.hakios.lowmem` starts
`lowmem=1` with no `lowmem=` on the line. Record the SoC's temperature; display, touch and Wi-Fi as on the usual line.

**3. The block, both codecs, without a client.** Same boot. As root: `sysctl -w kern.hakios.mfc_start=1`. Expect it to
return within a few seconds with no error, and on the console:

    STARLTE MFC: power: the domain on; SMC 0x82000410 (1, 0x...), the DTZPC restore, returned 0     (or: the domain was on already)
    STARLTE MFC: switched on: pd-mfc config ..., status 0xf ...
    STARLTE MFC: power: the SysMMUs: CTRL 0x... (version 0x...) and 0x... (version 0x...)
    STARLTE MFC: power: the block: version 0x..., firmware register 0x...
    STARLTE MFC: firmware: /firmware/mfc_fw.bin of VENDOR (...): N bytes in R reads, CRC-32 ...
    STARLTE MFC: firmware: mfc_fw.bin, N bytes, at 0xce000000; its context at 0xce100000
    STARLTE MFC: firmware: the firmware runs: its date YY-MM-DD (kind X), register 0x...; the block's version 0x...
    STARLTE MFC: self-test (H.264, frames in the window): instance N: 176x144 shown of 176x144, 176 bytes a row, ...
    STARLTE MFC: self-test (H.264, frames in the window): frame tag 100: CRC 0xd1ffb670, right     (101 to 105: 0xc0a84809 0x4c045182 0xbbd7939f 0x82230b84 0xcd52fb70)
    STARLTE MFC: self-test (H.264, frames in the window): 6 frames shown, 6 with the right CRC, of 6, in N us (errno 0; 0 errors, 0 odd answers)
    STARLTE MFC: self-test (H.264, frames in XNU's memory): N frames of N bytes, the first at 0x..., N of them below the firmware's own address 0xce000000
    STARLTE MFC: self-test (H.264, frames in XNU's memory): 6 frames shown, 6 with the right CRC, of 6, ...
    STARLTE MFC: self-test: H.264 passed both ways
    STARLTE MFC: ready: H.264 and (once its own self-test has passed) HEVC, 8-bit 4:2:0 frames; anything else is left to software
    STARLTE MFC: self-test (HEVC, frames in the window): instance N: 176x144 shown of 176x144, ...
    STARLTE MFC: self-test (HEVC, frames in the window): frame tag 100: CRC 0x9312274d, right       (101 to 105: 0xa17b91bb 0x4b061988 0x9c853e8d 0xd08feb97 0x08348a73)
    STARLTE MFC: self-test (HEVC, frames in the window): 6 frames shown, 6 with the right CRC, of 6, ...
    STARLTE MFC: self-test (HEVC, frames in XNU's memory): 6 frames shown, 6 with the right CRC, of 6, ...
    STARLTE MFC: self-test: HEVC passed both ways

then `sysctl kern.hakios.mfc`: `switch on; ready; H.264 right, HEVC right; client none`. **This is the first time the
firmware is asked for HEVC on this line**: everything from `self-test (HEVC` on is new. The possible outcomes, each a
result to record in full: `WRONG` or `MARKED DAMAGED` frames, `HEVC is NOT what ffmpeg decodes ... it is not offered to
iOS` (H.264 stays; go on with the H.264 steps only), an `errno` from the instance or the header (the firmware refuses
the stream: the same), `THE BLOCK IS NOT UNDERSTOOD` (stop; hardware video is off until the next boot).

**4. The device alone** (`mfc=1` or the library's root; `mfc27test` on the root). Over the shell:

    mfc27test direct plain a720.mp4       # H.264 1280x720
    mfc27test direct plain a1080.mp4      # H.264 1920x1080 high, B-frames
    mfc27test direct seek a1080.mp4
    mfc27test direct plain h720.mp4       # HEVC 1280x720, open GOPs: CRA pictures with RASL pictures
    mfc27test direct plain h1080.mp4      # HEVC 1920x1080
    mfc27test direct seek h720.mp4        # lands on a CRA picture: its RASL pictures are dropped, nothing is WRONG
    mfc27test direct cont h720.mp4

Each must end `N frames right, 0 WRONG, ... 0 errors`; `plain` with N the clip's frame count and `0 dropped`; `seek` on
`h720.mp4` with a few dropped (the RASL pictures of the CRA it lands on: 1 with this clip) and none wrong; and each
run's line `0 pictures were shown from a frame given at an earlier call` (any other count is the fault of 20 Dec back). The kernel prints
`STARLTE MFC: device: a session: HEVC 1280x720, profile 1, ...` and at the end `the session ends: N access units in, N
frames out, 0 of them damaged and dropped, 0 errors`. If the first `direct` run is also the device's first open of the
boot, the `power:`, `firmware:` and `self-test` lines of step 3 come first (that is the lazy start; note how long the
open took).

**5. Through VideoToolbox** (the library's root and its boot image; **no `mfc=`, no `lowmem=` on the line**: this is
also the test of the one switch). The console must have, once `videocodecd` starts,
`SCIONMFC[pid]: the Exynos MFC's decoders registered for 'avc1' (0) and 'hvc1' (0); the software decoders stay behind them`.
For each clip, as launchd jobs:

    mfc27test sw plain CLIP ; mfc27test hw plain CLIP ; mfc27test any plain CLIP

| Clip | `sw` | `hw` | `any` |
|---|---|---|---|
| `a720.mp4`, `a1080.mp4`, `bars709.mp4`, `bars601.mp4` (H.264) | all frames right | all frames right, the same list; the kernel prints `device: a session: H.264 ...` | as `hw` |
| `h720.mp4`, `h1080.mp4` (HEVC) | all frames right | all frames right; the kernel prints `device: a session: HEVC ...`; the library `an HEVC session of ... on the block` | as `hw` |
| `a4k.mp4`, `h4k.mp4` (do not fit), `ilace.mp4` (fields), `odd.mp4` (854 wide: the rows), `h10.mp4` (10 bits) | all frames right | `no session`: the library's line says why | all frames right, decoded by software |

(`h10.mp4` under `sw` and `any`: the frames are counted, their CRCs are not ffmpeg's. The tool asks for 8-bit frames and
VideoToolbox's conversion from 10 bits rounds differently from ffmpeg's: 30 "WRONG" there is not a decoder's fault.)
| `corrupt.mp4` (64 bytes of noise every 200 KB) | record the count | no WRONG frame: damaged ones are dropped until the next key frame; the kernel's `the session ends:` line counts them | as `hw` |

Hardware against software against ffmpeg, frame for frame: `MFC27TEST_LIST=1` prints every frame's CRC for a diff.
Also `mfc27test hw seek` and `hw cont` on `a1080.mp4` and `h720.mp4` (no WRONG frame; on `h720.mp4` the seek's RASL
pictures come back dropped: this is the seek the library has to notice by the pictures' times), and two
`mfc27test hw paced a1080.mp4` at once: one gets the block, the other must say `no session` (or, with `any`, decode in
software), neither a wrong frame.

**6. A film in a player.** `avfprobe player h1080.mp4 10` and `avfprobe player a1080.mp4 10`: the item becomes ready,
the kernel's `the session ends:` line reads as many frames out as in and 0 dropped, no daemon dies.

**7. Load and heat.** `mfc27test sw loop=300 h1080.mp4`, two minutes idle, `mfc27test hw loop=300 h1080.mp4`, two
minutes idle (and the same pair on `a1080.mp4` if it has not been repeated since 13 Dec). Record each run's last two
lines (frames a second, the tool's and `videocodecd`'s processor time, the SoC's temperature before and after) and
`kern.hakios.thermal_max_mc` two minutes after each. The thermal limits and the governor are not touched. The hardware
run is expected to use less processor time than the software run; if it does not, or ends hotter, that is the finding.

Stop, and boot the usual line with `mfc=0`: a panic, an SError, a watchdog reset; any WRONG frame on the hardware path;
a decode error the software path does not give; `THE BLOCK IS NOT UNDERSTOOD`; a temperature at the end of the
hardware loop above the software loop's. Nothing persists across a boot: the library does nothing without the device,
and `mfc=0` on the line keeps the device away whatever the root has.

Playing a clip with sound is for the owner afterwards and is not part of these tests.

## The record: phone 2, 20 Dec 2026 (H.264 and HEVC; the one switch, the lazy start)

Kernel: xnu `mfc/ios27-codecs` with scion-kernel's `mfc/ios27-codecs`, on main's root with the library and the tools
written over the shell. Two boots: the usual line with `mfc=1` (steps 2 to 4, and step 5 with the library put on
`kern.exec_inject` by hand), then, with the fix below, a line with **no `mfc=` and no `lowmem=`** and
`;/usr/lib/mfc27.dylib,videocodecd` on `sweetinject=` (the one switch; all of steps 4 to 7 again).

| Step | Result |
|---|---|
| 2 (at boot) | the pool `16 of 16 pieces of 3584 KB below 4 GB`, `as found`, the window, `the stream reader, H.264: ... taken`, `the stream reader, HEVC: 176x144, profile 1, level 60, holds 3: taken`, `/dev/hakios-mfc is there`; no `power:` or `firmware:` line; `kern.hakios.mfc: switch on; off (not opened yet); H.264 not tested, HEVC not tested; client none`; `kern.hakios.lowmem: lowmem=1` with no `lowmem=` on the line |
| 3 (`kern.hakios.mfc_start=1`, 6 minutes after boot) | **passed**: `the firmware runs: its date 21-01-12`, H.264 6 of 6 right both ways (31 ms and 6.5 ms), `self-test: H.264 passed both ways`, HEVC instance `176x144 ... 7 slots`, six CRCs `0x9312274d 0xa17b91bb 0x4b061988 0x9c853e8d 0xd08feb97 0x8348a73` right both ways (28 ms and 5 ms), `self-test: HEVC passed both ways`; then `switch on; ready; H.264 right, HEVC right; client none` |
| the one switch | **passed**: with no `mfc=` on the line the same boot lines, `lowmem=1`, and `SCIONMFC[300]: the Exynos MFC's decoders registered for 'avc1' (0) and 'hvc1' (0)` |
| the lazy start | **passed**: the boot's first open was VideoToolbox's (`hw plain h720.mp4`): power, firmware, both self-tests and the clip's 180 frames right, all inside the run's 0.69 s |
| 4 (`direct`), fixed kernel | **passed**: `h720.mp4` plain 8 times 180 right; seek 90 right, 1 dropped; cont 150 right, 2 dropped; `h1080.mp4` 60 right; `t720.mp4`, `t1080.mp4` (plain, seek), `bars709.mp4`, `bars601.mp4` 60 right each; 0 WRONG anywhere, `0 pictures were shown from a frame given at an earlier call` every time; `h10.mp4`: `left to software: more than 8 bits a sample` |
| 5 (VideoToolbox, launchd jobs), fixed kernel | **passed**: `hw plain h720.mp4` 5 times 180 right (263 frames a second); `sw`, `any` 180 right; `hw seek` 90 right, 1 dropped; `hw cont` 180 right; `h1080.mp4` hw plain, hw seek, sw: 60 right; H.264 `t720.mp4`, `t1080.mp4` (plain, seek, cont), `bars709.mp4`, `bars601.mp4`: 60 right each; `hw plain h10.mp4`: `no session (-12906)` and the library's `the stream is left to software: more than 8 bits a sample`. The kernel's line each time: `device: a session: HEVC 1280x720, profile 1, level 93, 9 slots ...`, `the session ends: 180 access units in, 180 frames out, 0 of them damaged and dropped, 0 errors` |
| 6 (a player) | **passed**: `avfprobe player h1080.mp4 10`: `'hvc1' 1920x1080`, item status 1, 20 frames taken, the kernel's session 60 in, 60 out, 0 dropped; `t1080.mp4`: 35 frames taken, 60 in, 60 out |
| 7 (load), 40 s each, not 300 | `sw loop=40 h1080.mp4`: 1080 frames right, `videocodecd` 9.65 s of processor time (8.9 ms a frame), SoC 53.5 to 57.5 C. `hw loop=40 h1080.mp4`: 960 frames right, `videocodecd` 2.10 s (2.2 ms a frame), SoC 55.5 to 53.6 C; `kern.hakios.thermal_max_mc` 52540. The five-minute pair has not been run for HEVC |

Not run: `a4k`/`h4k`, `ilace`, `odd`, `corrupt` (the clips were sent over the console, 430 KB in 35 minutes: the small
ones only), two sessions at once, a film in Safari, anything with sound.

### The fault it found: HEVC pictures decoded into frames already shown

On the first kernel `direct plain h720.mp4` gave 1 to 6 WRONG frames of 180, different ones each run, and
`hw plain h720.mp4` one WRONG frame in one run of five; H.264 never. Read again with its cached lines dropped, every
such frame was right: memory had the picture, the processor's caches had lines of an older one. The tool then counted
`40 pictures were shown from a frame given at an earlier call` (10 of 60 on `h1080.mp4`, 0 on every H.264 clip).

The session wrote "available" (`D_AVAILABLE_DPB`) as the frames the firmware still held plus the one given at that
call, taking the mask for what the firmware may use at all. It is what the firmware may **decode into**. An HEVC slice
lets go of references before its picture is decoded, and the firmware put the picture into the frame just let go of:
one the client had been shown and had read (its lines cached; the driver dropped the cached lines of the frame given
at that call only), and in a player one that may still be on the screen. H.264 lets go of references after the
picture, so nothing showed on 13 Dec. Now only the frame given at a call is offered
(`drivers/media/mfc/hakios.mfc_session.h`); the model in `tools/mfc-session` refuses any other, and the kernel drops
the cached lines of whichever frame a picture went into and says so once a session if it is not the one given. On the
fixed kernel the count is 0 in every run and no frame is wrong.

Two faults of the test tool were found on the way and fixed: `direct` refused HEVC clips read by AVAssetReader (the
codec was set by the tool's own MP4 reader only), and it numbered frames by the plain presentation time, which in a
clip with B-frames read by AVAssetReader begins two frames late (now the output time, as VideoToolbox passes on).

The boot line: `;/usr/lib/mfc27.dylib,videocodecd` is 33 bytes and phone 2's line is 603 of the loader's 607. The test
line dropped `torch=1`, `cam_s9_cached=1` and `cam_idle_stop=3000` to fit. A root with the library needs that room
found for good before it can be anyone's usual image.

## The record: phone 2, 13 Dec 2026 (H.264; the kernel before the one switch)

That kernel had the ladder: `lowmem=1 mfc=4` ran the self-test at boot and stopped, `lowmem=1 mfc=5` went on to make
the device; its console lines began `4 (...)` and `5:` where today's begin `self-test (...)` and `device:`. The
hardware sequence, the session, the frames and the library's H.264 path are unchanged since.

**Run on phone 2, 13 Dec 2026** (kernel: xnu #141 + #134 with the frames' pool; `lowmem=1 mfc=4`, then `lowmem=1 mfc=5`
with `mfc27.dylib` in videocodecd):

| Test | Result |
|---|---|
| A (`lowmem=1 mfc=4`) | **passed**: frames in the window 6 of 6 right; frames in XNU's memory: 8 frames of 45056 bytes from 0x80241000, 6 of 6 right; `the self-test passed both ways` |
| start under `mfc=5` | `the frames' pool: 16 of 16 pieces of 3584 KB below 4 GB (the first at 0x80201000)`; `/dev/hakios-mfc is there`; `SCIONMFC[238]: the Exynos MFC's decoder registered for 'avc1'` |
| B (`direct`), 9 to 25 min after boot | **passed**, every frame's CRC ffmpeg's: `bars601.mp4` (640x480) 60 right, 0 WRONG; `bars709.mp4` (1920x1080) plain and seek 60 right; `t720.mp4` (1280x720 high, 3 B-frames) 60 right at 171 frames a second; `t1080.mp4` (1920x1080 high, 3 B-frames) plain, seek, cont, paced: 60 right each, 99 frames a second unpaced. 10 sessions, 0 errors, 0 damaged, no odd answer |
| C (through VideoToolbox), run as launchd jobs | **passed**: `hw plain t720.mp4` 60 right, 0 WRONG (241 frames a second; `videocodecd` 0.11 s of processor time), `sw plain t720.mp4` 60 right (117 frames a second; 0.44 s); `hw plain` and `hw seek t1080.mp4` 60 right (90 to 98 frames a second); `hw cont t720.mp4` 60 right; `sw plain bars601.mp4` 60 right, `sw plain bars709.mp4` 60 right (73.5 frames a second). Again after the change to decode order: `hw plain t720.mp4`, `hw plain` and `hw seek t1080.mp4`, 60 right each. The earlier crash in `VTDecompressionSessionCreate` was the dev shell's: see "Run the tools as launchd jobs" |
| D (load and heat), as one launchd job, 1920x1080 | **passed; the block wins**: `sw loop=300 t1080.mp4`: 2460 frames right, 0 WRONG; `videocodecd` 55.4 s of processor time (22.5 ms a frame), the tool 8.7 s; SoC 51.7 C before, 54.5 C after; the hottest big core, once a minute, 50.5 to 55.4 C. `hw loop=300 t1080.mp4`: 2820 frames right, 0 WRONG; `videocodecd` 9.4 s (3.3 ms a frame), the tool 6.1 s; SoC 53.5 C before, 48.8 C after; hottest big core 48.6 to 51.5 C. `kern.hakios.thermal_max_mc` about two minutes after each: 48809, 46904. (The tool's loop gave 8 to 9 frames a second, not the clip's 30: its pacing and a new session for every pass; the comparison is per frame.) |

(`t720.mp4` and `t1080.mp4`: `testsrc2`, 2 s, as `a720.mp4`/`a1080.mp4` but at 110 and 160 kbit/s, small enough for the
console.)

### Run the tools as launchd jobs

Started from the dev shell, a tool that makes a VideoToolbox session crashes inside `VTDecompressionSessionCreate`
(a null pointer + 0x10), and an `AVURLAsset` has no tracks (AVFoundation -11819). Neither is a fault of the port's
video: the shell is in launchd's system session (docs/ios27/DEVSH.md), where the per-user services VideoToolbox and
AVFoundation talk to (`videocodecd`'s decompression service, `mediaplaybackd`) cannot be looked up; VideoToolbox
does not check for the missing client before it uses it. The same binaries started by launchd in the user's session
(a plist with `UserName`, `RunAtLoad` and `ProgramArguments`, `launchctl bootstrap system FILE`) work: one `avc1`
track, AVAssetReader gives every frame, the session is made and decodes in `videocodecd`. Tests C and D are run that
way.

`avfprobe` (`tools/ios27/video/avfprobe.m`, on the root with `ENABLE_VIDEO_MFC=1`) is the AVFoundation side:
`asset FILE` (tracks), `reader FILE` (AVAssetReader, counts frames), `player FILE SECONDS` (an AVPlayer, muted and at
volume 0, with a video output it polls; it refuses a file with an audio track), `serve DIR PORT SECONDS` (a small
HTTP server on 127.0.0.1 with byte ranges, for a `<video>` page in Safari; it prints each request).

### A film in a player (13 Dec 2026, phone 2)

Two faults stood between a decoder that passed C and a film that plays, and neither showed in C:

- `mediaplaybackd` aborted on every player item, in any app, hardware or software decoder alike: the fork's
  framebuffer published `DisplayPipePlaneBaseAlignment` as a number, and the media stack reads that property as a
  dictionary with a key `PlaneBaseAlignmentLinear`. xnu #143 (`sweetfb_align=1`) publishes the dictionary.
- With that fixed, the hardware decoder gave a player one frame and dropped the rest: "Frames come out in decode
  order", above.

With both (`lowmem=1 mfc=5 sweetfb_align=1`), `avfprobe player` on `bars601.mp4`, `t720.mp4` and `t1080.mp4`: the
item becomes ready, the kernel's line for each session reads `60 access units in, 60 frames out, 0 dropped`, and no
daemon dies.

Safari (a page with a muted `<video autoplay loop playsinline>` of `t720.mp4`, served by `avfprobe serve`, opened
with `uiopen` from a launchd job): the film plays and loops in real time (`readyState` 4, `currentTime` advancing a
second a second, no error; two pictures of the screen 80 s apart show different frames). There the block is not
used: WebKit's session has its own pixel-buffer pool, whose frames are not made with the block's property, so the
library says `a frame of the pool will not do ...: software` at each pass and the software decoder plays it, as
designed. Why WebKit's frames will not do is open. (The page's one reload on opening is the WebContent fault the
port already has, not video.)

**Open, and the reason the switch is off by default: frames that were shown are not given back.** After about 40 s of
that looping film (some 15 sessions), no frame could be made for the block any more: `mfc27test direct` on
`t720.mp4` and `t1080.mp4` said `a frame made for the block will not do: why 2`, and went on saying so with Safari,
WebKit's processes, `mediaplaybackd` and `videocodecd` all killed. Killing `backboardd` gave them back at once (60
right, 0 WRONG again). So the surfaces of frames an app has put on the screen stay held on the render server's side
(by it or by what it imports them into) after their film is gone; with the switch on those are surfaces made with the
block's property, each on a piece of the frames' pool, and 16 pieces do not last. Until that is found: playback goes
on in software (it did, with no fault), and the block comes back at the next boot or respring. The tests above did
not meet it because none of them puts a frame on the screen. The same holding would apply to ordinary video frames
without the switch, as memory that is not returned; not measured.

## What is not known until a phone runs it

HEVC, the lazy start and the one switch ran on 20 Dec 2026 (the record above). Still open:

- Whether `videocodecd` is where every client's decode lands on this root (a client that decodes in its own process
  does not have the library, and decodes in software). WebKit's frames do not have the property today: software.
- A damaged HEVC stream (`corrupt.mp4`), two clients at once, and five minutes of load, on a phone.
- A film with sound in a player, and whether frames that were put on the screen come back ("A film in a player").

## What is not here

- Encode (above). 10-bit HEVC. 4K. Fields. `hev1`. More than one hardware session at a time. VP9 and the older
  codecs (nothing on iOS would send them here). AV1 (not in the hardware).
- Protected (DRM) playback: not attempted, and not planned.
- Frames that were shown given back ("A film in a player"): open, and why the switch is off by default.
- Switching the block off again when no client has it: the domain stays on from the first open to the next boot.
- The interrupt (SPI 356): answers are polled.
- The SysMMUs as a fence ("Whose memory the block writes").
