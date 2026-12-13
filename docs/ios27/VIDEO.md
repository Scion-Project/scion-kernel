# Hardware video on iOS 27 (the Exynos 9810's MFC)

Status: stages 1 and 2 of the port. Stage 2's decode **ran right on phone 2 (13 Dec 2026)** straight through the
device, up to 1920x1080 with B-frames, every frame's CRC ffmpeg's; through VideoToolbox it is **not yet tested** (the
test tool crashes inside VideoToolbox; see the phone test), so nothing here says yet that an app's video is decoded
by the block. Off by default (`mfc=` not
given: nothing mapped, read or written; the decoder library is not on the root unless `ENABLE_VIDEO_MFC=1` built it).
Without both, iOS 27 decodes and encodes all video in software, as before. Stage 1 decodes nothing; stage 2 decodes
H.264, 8 bits, 4:2:0, frames only, up to 1080p, and leaves everything else to iOS's software decoder.

## The parts

| Part | Where | What it does |
|---|---|---|
| The stream reader | `drivers/media/mfc/hakios.mfc_stream.h` (copied into the iOS 27 tree by `profiles/ios-27.copy`) | reads an H.264 or HEVC sequence parameter set (AVCC/HVCC style NALs or Annex B): size, bit depth, chroma format, fields, level, frames held; works out a session's memory and says whether the block takes the stream or software keeps it, and why; plain C, no allocation, bounded on any input |
| The firmware rules | `drivers/media/mfc/hakios.mfc_fw.h` (copied likewise) | where the firmware file comes from (`/firmware/mfc_fw.bin` of the phone's VENDOR partition), the checks on it (size, not blank), the layout of the block's memory, the version register's meaning; plain C |
| Their test | `tools/mfc-stream-test.sh` (CI) | 17 recorded streams against ffmpeg's own reading of them, the iOS 16.5 driver's self-test stream, 40000 generated parameter sets written by an independent bit writer, every prefix and 20000 mutations of each stream, 50000 buffers of noise (under the address and undefined-behaviour sanitizers); the firmware read out of ext4 images made by `mke2fs` (present, absent, too long, too short, blank, not ext4); 25 variants broken on purpose, each of which must fail |
| The recorded streams | `tools/mfc-stream/recorded.h`, made by `tools/mfc-stream-fixtures.sh` | parameter sets of streams encoded from ffmpeg's test pattern by x264 and x265, with the values ffmpeg reads from them. No film, no camera footage, nothing of Apple's or Samsung's |
| The driver | the fork's `bsd/dev/starlte_mfc.c` (`mfc=1`, `2` or `3`) | stage 1: a look, the block powered and its version read, the firmware loaded and its date read |
| The session | `drivers/media/mfc/hakios.mfc_session.h` (copied likewise) | stage 2: one decode session with the firmware: the instance, the header, the buffers, an access unit into a frame, the drain, the close; what is checked of the firmware's answers; which frames are damaged and never shown; when the block is dead. Plain C over four callbacks (register read and write, wait for an answer, clear memory) |
| Its test | `tools/mfc-session-test.sh` (CI) | the session against a model of the firmware written from the documented command protocol (there is no recording of a decode to replay: see "What is not known"), over made-up streams with sync frames, references, display order unlike decode order, every kind of error, and a client that holds frames as the library does; 45 variants broken on purpose, each of which must fail |
| The device | `drivers/media/mfc/hakios.mfc_dev.h` | `/dev/hakios-mfc`: four ioctls (open a session for a header, would this surface do, decode one access unit into this surface, close) |
| The decoder | the fork's `bsd/dev/starlte_mfc_dec.c` (`mfc=4`, `5`) | stage 2: the self-test (the 16.5 line's six-frame stream decoded twice, each frame's CRC against ffmpeg's), then the device |
| The frames | the fork's `iokit/Kernel/arm/SweetSurface.cpp` | with `mfc=5`, a two-plane IOSurface made with the property `HakiosMFCFrame` gets memory in one piece below 4 GB, which the block can write to (192 MB of such surfaces at most; past that, or when no such memory is to be had, an ordinary surface, which the device refuses) |
| The library | `tools/ios27/video/mfc27.c` -> `/usr/lib/mfc27.dylib`, inserted into `videocodecd` (`tools/ios27/fullroot/steps.d/95-video.sh`, `ENABLE_VIDEO_MFC=1`) | registers one more H.264 decoder with VideoToolbox, under its own name, in front of the software decoder; refuses at the start of a session whatever the hardware cannot do |
| The phone test's tool | `tools/ios27/video/mfc27test.m` -> `/usr/local/bin/mfc27test` | a clip decoded by hardware, by software, or straight through the device; every frame's CRC against ffmpeg's; processor time and SoC temperature |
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
| 2 | `mfc=4` (self-test only), `mfc=5` (names kept from 16.5) | H.264 decode: sessions, `/dev/hakios-mfc`, the decoder in `videocodecd` | written; awaiting stage 1's phone test, then its own |
| 3 | the same | HEVC, 8 bits | not written (the reader and the session's memory sums already know HEVC) |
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

### Stage 2, exactly

`mfc=4`: stage 1's three steps, then the self-test and nothing else. The 16.5 line's test stream (six frames of H.264
baseline, 176x144, x264 over ffmpeg's test pattern) is decoded twice and each frame's CRC-32 compared with what ffmpeg
decodes: once with the frames in the block's own window, once with the frames in XNU's memory (one piece each, below
4 GB), which is where an app's frames are. The second pass also says how many of its frames lay below the window's
address. iOS is told of no decoder.

`mfc=5`: `mfc=4`, and when both passes are right, `/dev/hakios-mfc`, for one client at a time. With the library on the
root (`ENABLE_VIDEO_MFC=1`), `videocodecd` then has one more decoder for `avc1`: "H.264 (Exynos MFC)",
`org.scion.videodecoder.avc.exynos-mfc`, marked hardware accelerated, which is what VideoToolbox orders its candidates
by. It does not take the name of Apple's hardware decoder, and the software decoders stay registered behind it.

**Take it, or leave it to software, before the first frame.** When a session starts the library hands the stream's
parameter sets to the kernel, whose reader (`hakios.mfc_stream.h`) gives a verdict. The session is refused, and
VideoToolbox goes on to its next candidate, the software decoder, when:

- the device is not there (no `mfc=5`, or the self-test failed), has its one client, or the block is dead;
- the reader leaves the stream: more than 8 bits, not 4:2:0, fields may follow, a crop at the top or left, a session
  that does not fit the window (4K), frames that would take more than 128 MB of XNU's memory;
- the firmware reads the header differently from the reader (size, crop), or asks for buffers that make no sense;
- a frame of the session's pixel-buffer pool is not one the block can write to: not made with the property, its memory
  not in one piece below 4 GB, its rows not the firmware's length. The last is a real limit today: the block's rows
  are the width rounded up to 16 and the fork's IOSurface rows are rounded up to 64, so widths such as 720, 480 and 854
  go to software (1920, 1280, 1088, 640 and 320 do not).

**After the first frame** there is no going back within a session, so what can only happen then never shows a broken
picture instead: an access unit the firmware refuses, a decode it flags (a warning counts), an access unit too large for
the stream buffer, a frame flagged when shown: that frame and every frame decoded after it are marked damaged until the
next IDR picture decodes clean, and a damaged frame is given to VideoToolbox as dropped, with no picture. A frame shown
from memory that is not the session's ends the session. No answer in two seconds, or an answer the protocol does not
have, and the block is "dead": its processor stopped, the surfaces it had kept for good (nothing says it stopped
writing), every later session refused until the next boot, so video goes back to software.

**Whose memory the block writes.** The SysMMUs pass addresses through, as on the 16.5 line, so the block can write
anywhere below 4 GB that it is told to, or that a firmware bug sends it. What stands between a hostile stream and XNU's
memory is: the reader refusing what the session was not sized for; the session checking the firmware's own numbers
against the reader's; every frame's address coming from a surface the kernel looked up itself, checked (planes inside
the surface, large enough for the firmware's stated plane sizes, one piece) and holds for as long as the block may use
it; and Samsung's firmware. Page tables are not among them. Programming the SysMMUs to map only the window and the
session's frames is the next hardening step and is not in this stage; it is the reason `mfc=5` stays a test switch.

**Frames come out in decode order.** VideoToolbox asks a decoder for its frames in the order they are decoded and puts
them in display order itself; a player asks the decoder to finish its delayed frames as soon as the first picture is
in. The firmware's default is the other way: it holds each picture until the stream's reorder depth has passed, and
"finish" means the end-of-stream drain, after which nothing more decodes. A session opened by the device therefore
sets the firmware's display-delay option with a delay of 0 before the header (`mfc_session_decode_order`; the kernel's
self-test keeps the default and its six CRCs), so each access unit's picture is shown by its own decode call, the
library has nothing waiting, and "finish delayed frames" is a no-op. Without it a player got one frame and 59 dropped.

Not carried from 16.5: frames copied out of the window (`mfc_zc=0`), the interrupt (`mfc_irq=1`; answers are polled),
`mfc_int_khz=` and `mfc_mif_khz=`, the idle power-down, HEVC, the HEIF path.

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

Stage 2 takes the way that reserves no more RAM: the block decodes straight into the client's own IOSurfaces (the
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
| HEVC 1920x1080 (stage 3) | 10.0 MB | 3.0 MB | 48.5 MB | taken |
| HEVC 3840x2160 (stage 3) | 21.9 MB | 11.9 MB | 191.0 MB | left: frames over 128 MB |
| any 10-bit, 4:2:2 or 4:4:4 stream | | | | left to software |

So H.264 1080p fits with 18 MB to spare, and 4K does not: H.264 4K misses the window by under a megabyte and its
frames alone are 180 MB; HEVC 4K fits the window but not the frames' allowance. 4K stays in software until either the
window grows (RAM held back from XNU) or the allowance does, and neither is proposed here.

The frames are XNU's ordinary memory, taken only while a session is open and given back when it ends: 128 MB at most for
one session's frames by the reader's verdict, 192 MB at most for all such surfaces (the pool keeps a few more than the
block holds). They must each be one piece below 4 GB; on a system whose free memory is in small pieces the allocation
fails, the surface comes out ordinary, the device refuses it and the stream goes to software.

### Where memory below 4 GB comes from: `lowmem=1`

Measured on phone 2 (12 Dec 2026, stage 2's first run): the first pass of `mfc=4` decoded 6 of 6 frames right with
the frames in the window, and the second stopped at "no piece of 45056 bytes below 4 GB for frame 0". A diagnostic
kernel showed why. The kernel's RAM window, and so the VM's page array, starts at 0x880000000; all RAM below 4 GB is
the extra RAM, pages beside the array, and XNU's contiguous allocator walks the array only. So IOKit gave nothing in
one piece below 4 GB, ever. (It also gave one-page and not-contiguous buffers above their 32-bit mask without a word;
that is fixed for every caller in the fork, see `drivers/core/hakios.lowmem.h`.)

Four ways to get frames the block can address were weighed:

| Way | For | Against |
|---|---|---|
| The VM's own RAM below 4 GB, in one piece per frame (`lowmem=1`) | what stage 2 was written for: nothing copied, no RAM held back, 1.9 GB to find pieces in | the allocator has to learn to walk the extra RAM; a piece may need used pages moved |
| A second carve-out for frames | simple, always there | 45 MB (1080p) to 192 MB taken from iOS for good, used only while a video plays |
| Decode into the window, copy each frame out | no allocator change | the window (31 MB for a session) cannot hold 1080p's frames (45 MB) beside the session; and a copy of every frame is the CPU time and heat the block is there to save |
| The block's SysMMUs (any page, mapped for the block) | lifts the limit, and is the hardening step named above | a bring-up of its own: page tables, faults, the firmware's own mappings; stage 1 read the SysMMUs as version 0 with CTRL 0x4 |

Taken: the first, with a pool. The fork's `vm_page_find_contiguous()` walks the extra RAM when the caller's ceiling
is below the page array, behind the boot-arg **`lowmem=1`** (off by default). Without it IOKit gives nothing below
4 GB and says so, `mfc=4`'s second pass reports no memory, `mfc=5` makes no device, and video stays in software. So
hardware decode needs both on the line: `lowmem=1 mfc=5`.

**The frames' pool.** Phone 2, 13 Dec 2026, `lowmem=1`: at boot the VM gave `mfc=4`'s frames below 4 GB and the
self-test passed both ways; four minutes after boot 1 MB in one piece below 4 GB was had, 2 MB and 4 MB were not
(141935 of 738916 pages wired, spread over the whole low bank; the allocator scanned all 359907 low pages and could
move nothing). A 1920x1088 frame is 3.1 MB in one piece, asked for when a video starts. So under `mfc=5` the surfaces'
driver takes 16 pieces of 3.5 MB (56 MB) below 4 GB when it starts, early in boot, and keeps them: a frame that fits a
piece gets the lowest free one, zeroed, and gives it back when its surface goes (`hakios.mfc_session.h`, `mfc_pool_*`;
a piece that comes back still mapped by somebody leaves the pool). A larger frame (4K) is asked of the VM there and
then and will usually not be had: that video stays in software. The pool is the price of `mfc=5` and is not taken
without it; it is the carve-out's cost only while the switch is on, and with no change to the loader or the device
tree. The SysMMUs remain the next step: they would make the frames' addresses the block's own, stop the block from
writing anywhere else, and give the pool's RAM back.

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

## Phone test, stage 2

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

**Open, and a reason `mfc=5` stays a test switch: frames that were shown are not given back.** After about 40 s of
that looping film (some 15 sessions), no frame could be made for the block any more: `mfc27test direct` on
`t720.mp4` and `t1080.mp4` said `a frame made for the block will not do: why 2`, and went on saying so with Safari,
WebKit's processes, `mediaplaybackd` and `videocodecd` all killed. Killing `backboardd` gave them back at once (60
right, 0 WRONG again). So the surfaces of frames an app has put on the screen stay held on the render server's side
(by it or by what it imports them into) after their film is gone; under `mfc=5` those are surfaces made with the
block's property, each on a piece of the frames' pool, and 16 pieces do not last. Until that is found: playback goes
on in software (it did, with no fault), and the block comes back at the next boot or respring. The tests above did
not meet it because none of them puts a frame on the screen. The same holding would apply to ordinary video frames
without `mfc=5`, as memory that is not returned; not measured.

The run as written (not all of it done yet):


Only after stage 1's test passed on the same phone. Silent: the clips have no audio track, nothing is played and
nothing is drawn; no sound, vibration or light. No owner-present step.

**A. `lowmem=1 mfc=4` (kernel only; any root; a kernel with the fork's `lowmem=`).** Expect, after stage 1's `mfc=3`
lines:

    STARLTE MFC: 4 (frames in the window): instance N: 176x144 shown of 176x144, 176 bytes a row, planes of ... bytes, N slots; ...
    STARLTE MFC: 4 (frames in the window): frame tag 100: CRC 0xd1ffb670, right          (and tags 101 to 105, each "right")
    STARLTE MFC: 4 (frames in the window): 6 frames shown, 6 with the right CRC, of 6, in N us (errno 0; 0 errors, 0 odd answers)
    STARLTE MFC: 4 (frames in XNU's memory): instance N: ...
    STARLTE MFC: 4 (frames in XNU's memory): N frames of N bytes, the first at 0x..., N of them below the firmware's own address 0xce000000
    STARLTE MFC: 4 (frames in XNU's memory): frame tag 100: CRC 0xd1ffb670, right        (and 101 to 105)
    STARLTE MFC: 4 (frames in XNU's memory): 6 frames shown, 6 with the right CRC, of 6, in N us (errno 0; 0 errors, 0 odd answers)
    STARLTE MFC: 4: the self-test passed both ways

Anything else after a `4` (`WRONG`, `MARKED DAMAGED`, `FROM NO FRAME OF OURS`, fewer than 6 frames, `NOT what ffmpeg
decodes`, `right with the frames in the window, NOT with them in XNU's memory`, `THE BLOCK IS NOT UNDERSTOOD`) is the result: record
the lines in full and stop. The count of frames "below the firmware's own address" matters: when it is not 0 and the
pass is right, the firmware takes frames below its base.

**B. `lowmem=1 mfc=5`, the device alone (root built with `ENABLE_VIDEO_MFC=1`, `devsh=1`).** Expect also
`STARLTE MFC: 5: /dev/hakios-mfc is there (...)`. Clips: `tools/mfc-test-clips.sh DIR` on a computer (ffmpeg's test
pattern and colour bars, no audio, a few seconds each, with each clip's frame CRCs as ffmpeg decodes it in `NAME.crc`),
copied to the phone. Then, over the shell:

    mfc27test direct plain a720.mp4      # 1280x720
    mfc27test direct plain a1080.mp4     # 1920x1080 high, B-frames
    mfc27test direct plain bars601.mp4   # 640x480
    mfc27test direct seek a1080.mp4

Each must end `N frames right, 0 WRONG, 0 dropped, 0 errors` with N the clip's frame count (`seek`: the frames after
the drain are not counted against ffmpeg's by order; `0 errors`). This is the kernel's half with an app's kind of
frames and without VideoToolbox.

**C. `lowmem=1 mfc=5`, through VideoToolbox.** The console must have `SCIONMFC[pid]: the Exynos MFC's decoder registered for
'avc1' (0); ...` once `videocodecd` starts. For each clip, three runs:

    mfc27test sw plain CLIP ; mfc27test hw plain CLIP ; mfc27test any plain CLIP

| Clip | `sw` | `hw` | `any` |
|---|---|---|---|
| `a720.mp4`, `a1080.mp4`, `bars709.mp4`, `bars601.mp4` | all frames right | all frames right, the same list; the kernel prints `5: a session: ...` | as `hw` |
| `a4k.mp4` (does not fit), `ilace.mp4` (fields), `odd.mp4` (854 wide: the rows), `h1080.mp4` (HEVC) | all frames right | `no session`: the library's line says why | all frames right, decoded by software |
| `corrupt.mp4` (64 bytes of noise every 200 KB) | record the count | no WRONG frame: damaged ones are dropped until the next key frame; the kernel's `the session ends:` line counts them | as `hw` |

Hardware against software against ffmpeg, frame for frame: `MFC27TEST_LIST=1` prints every frame's CRC for a diff.
Also `mfc27test hw seek a1080.mp4` and `hw cont a1080.mp4` (no WRONG frame), and two `mfc27test hw paced a1080.mp4` at
once: one gets the block, the other must say `no session` (or, with `any`, decode in software), neither a wrong frame.

**D. Load and heat.** `mfc27test sw loop=300 a1080.mp4`, two minutes idle, `mfc27test hw loop=300 a1080.mp4`, two
minutes idle. Record each run's last two lines (frames a second, the tool's and `videocodecd`'s processor time, the
SoC's temperature before and after) and `kern.hakios.thermal_max_mc` two minutes after each. The thermal limits and
the governor are not touched. The hardware run is expected to use less processor time than the software run; if it
does not, or ends hotter, that is the finding.

Stop, and boot without `mfc=`: a panic, an SError, a watchdog reset; any WRONG frame on the hardware path; a decode
error the software path does not give; `THE BLOCK IS NOT UNDERSTOOD`; a temperature at the end of the hardware loop above the
software loop's. Nothing persists across a boot: the switch is on the command line and the library does nothing without
the device.

Playing a clip with sound is for the owner afterwards and is not part of these tests.

## What is not known until a phone runs it

- Whether the firmware starts at all (stage 1), and so everything about a decode: the session test runs against a model
  written from the command protocol as Samsung's public driver documents it, not against a recording; no decode has
  been recorded on either line.
- Whether the firmware takes frame addresses below its own base (0xCE000000). XNU's memory below 4 GB is mostly below
  it. The self-test's second pass answers this before any app's frame is tried.
- Whether VideoToolbox's pool passes the surface property and the row alignment on (the library checks one frame at
  the start of the session, and says so when not).
- Whether `videocodecd` is where every client's decode lands on this root (a client that decodes in its own process
  does not have the library, and decodes in software).

## What is not here

- HEVC on iOS 27 (stage 3). Any encode on either line. 4K. Fields. More than one hardware session at a time.
- 10-bit, 4:2:2, 4:4:4, VP9, AV1: software.
- Protected (DRM) playback: not attempted, and not planned.
- The interrupt (SPI 356): both stages poll.
- The SysMMUs as a fence (above, "Whose memory the block writes").
