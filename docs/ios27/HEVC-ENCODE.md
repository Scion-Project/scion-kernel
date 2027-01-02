# HEIC writing on the S9 and the Pixel 10: a software HEVC encoder for iOS 27

Status (26 Dec): **HEIC pictures are written** with iOS's own software encoder, which this library registers in videocodecd (the
default; needs no boot argument). Seen in iOS 27.3 (24C69) on the Pixel 10's kernel under QEMU: chronod's 48 icon files, all
decoded on a Mac to the right icons; before, 0 bytes each. **Not yet run on a phone.** The kvazaar encoder (`hevcenc=1`) cannot
write HEIC: see "Tile sessions".

| `hevcenc` | what is registered for `hvc1` |
|---|---|
| not there, or 2 | iOS's own software encoder, `com.apple.videotoolbox.videoencoder.hevc.vcp` |
| 1 | kvazaar, `org.scion.videoencoder.hevc.kvazaar`: compression sessions only, no HEIC |
| 0 | nothing |

`ENABLE_HEVC_ENC=0` leaves the library off the root.

## Tile sessions

CMPhoto does not make a compression session for a HEIC picture. It makes a *tile* compression session, for a picture of any size
(the icons are 84x84), and the session's work is done in videocodecd. When such a session is made, VideoToolbox asks the encoder's
class (version 3 or later) for four further functions, after those of a compression session: start a tile session, prepare,
encode a tile, complete the tiles. An encoder without the first one is passed over, and when no other is left the session fails
with -12782 ("unsupported operation"). That is the same error as with no encoder at all, so the first tests did not tell the two
apart. Under QEMU with `hevcenc=1`, in videocodecd, chronod and PosterBoard alike, every write failed this way.

iOS's own software encoder has start, encode and complete for tiles (prepare may be absent). Only its registration is missing
on iOS, and the library makes up for that. Giving kvazaar the tile functions would work too, but gains nothing: iOS's encoder is
there, and has NEON code.

## What is broken

Every HEIC picture written on the S9 fails. ImageIO writes HEIC through CMPhoto, and CMPhoto encodes each picture with
VideoToolbox as HEVC (`hvc1`). VideoToolbox finds no `hvc1` encoder, and CMPhoto gives up with -12782. Seen on the phones:

- PosterBoard cannot save its wallpaper snapshots, so the wallpaper previews (the lock screen gallery, the switcher in the
  wallpaper settings) have black backgrounds;
- chronod logs `CMPhotoCompressionSessionAddImage` -12782 (codec `hvc1`) for every widget icon it writes, 137 in one log.

## Why there is no HEVC encoder

Learnt by reading the 24B156 userland (iOS 27.2.1) by disassembly; described here, nothing copied.

- VideoToolbox loads its encoders from a fixed list of plug-ins, each with a registration function. For HEVC there are two:
  Apple's hardware encoder (it registers only when the `AppleAVE2Driver` service is there; the S9 has none, see VIDEO.md)
  and the software encoder in `VCPHEVC.videocodec`. On iOS 27 that plug-in's registration function returns without
  registering anything, although its function that makes an encoder instance is still exported. The software encoder
  is registered on macOS. So on the S9 no `hvc1` encoder exists at all.
- CMPhoto asks VideoToolbox for an encoder with one of three specifications: hardware preferred (its default), software
  preferred, or hardware required. The default lets a software encoder be used, so **a software encoder is enough** for
  every writer above.
- Where encoding runs: VideoToolbox can encode in a separate process (`videocodecd`, by a feature flag) or in the
  client's own process (an entitlement or a session option allows that). An encoder registered in `videocodecd` serves
  the clients whose encodes go there; whether PosterBoard's and chronod's do is the phone test's first question (below).
- What CMPhoto asks of an encoder: a session for one picture at a time. It sets about 25 properties at once, and a refused
  property fails the picture. Some properties matter to the picture: quality; profile (HEVC Main, Main Still, Monochrome
  for an alpha plane, Main 10 and others for deeper formats); colour (matrix, primaries, transfer); one key frame, no
  reordering. The rest ask for nothing an all-intra encoder does not already do: real time, frame rate, byte budget,
  priority, tiling requirements, raw output, and so on. Each picture must come back as one IDR picture. The format's
  three parameter sets (VPS, SPS, PPS) are given with 4-byte unit lengths, as a HEIC item stores them.
- The encoder interface (VideoToolbox's private encoder class, version 3: start a session with the picture size, encode a
  frame, complete frames, the supported properties, set properties, prepare) and the session's functions (emit a frame,
  set the pixel buffer attributes) are the same on iOS 27 and macOS 27, so the encoder can be tested on a Mac.
- `VTRegisterVideoEncoderWithInfo` writes the registration record itself: VideoToolbox's own name ("Dynamically
  Registered hvc1 Video Encoder"), rating 0, and "not for sandboxed encodes". The encoder's ID is taken from the info's
  `CMClassImplementationID` (without one it is `anon-N`); other info keys are kept, such as "not hardware accelerated".

## What it is

This and the next section are mostly about the kvazaar encoder (`hevcenc=1`).

`tools/ios27/hevcenc/`:

| File | What |
|---|---|
| `hevcenc_core.c`, `.h` | one picture (NV12, I420 or 8-bit grey; any stride, any size up to 8192) in, one IDR picture of HEVC Main out, as parameter sets plus slices with 4-byte lengths. kvazaar does the encoding |
| `hevcenc27.c` | the VideoToolbox encoder: registered for `hvc1` with the ID `org.scion.videoencoder.hevc.kvazaar`, **as software** (it answers "no" to `UsingHardwareAcceleratedVideoEncoder`). It never takes Apple's encoder's ID or name, so a client that requires hardware still finds none |
| `kvazaar.sh` | kvazaar fetched at a pinned commit and built as a static library (host or iOS) |
| `build.sh` | `hevcenc27.dylib` and `heicprobe` for the phone (arm64, or arm64e for the Pixel 10; ad hoc signed) |
| `heicprobe.c`, `heicprobe.plist` | the phone test's probe and its launchd job |
| `hevcenc27test.c`, `mac-test.sh` | the encoder through VideoToolbox on a Mac |
| `../fullroot/steps.d/97-hevc-enc.sh` | the root step (on by default since 18 Dec; `ENABLE_HEVC_ENC=0` leaves it out) |

How it answers CMPhoto:

- **Quality** 0..1 maps to a fixed QP: 1.0 gives 10, 0.75 gives 20, 0.5 gives 30, 0 gives 51 (monotonic; a missing quality is
  taken as 0.75).
- **Profiles:** Main, Main Still and Monochrome are taken. Monochrome is coded as Main with flat chroma, which every HEVC
  decoder reads. Main 10, 4:2:2 and 4:4:4 are refused (`kVTPropertyNotSupportedErr`) rather than silently coded as 8-bit
  4:2:0.
- **Pixel formats** asked of VideoToolbox: `420f`, `420v`, `y420`, `f420`, `L008`. VideoToolbox converts anything else
  (BGRA, for example) into one of them.
- **Colour:** VideoToolbox's colour properties, or else the picture's attachments, go into the stream's VUI (as H.273
  code points) and into the format's extensions; full or video range comes from the pixel format.
- **Odd sizes:** 4:2:0 HEVC crops only in steps of two. A picture with an odd width or height is coded one column or row
  larger, with the edge repeated, and the format's clean aperture gives the true size.
- **Timing:** each picture is emitted before encode returns; complete-frames has nothing to wait for.
- **Console:** `SCIONHEVC[pid]:` lines, at registration and for the first three pictures of a session (size, ms, bytes),
  then every hundredth. A session's end gives a summary.

### kvazaar

- [kvazaar](https://github.com/ultravideo/kvazaar) v2.3.2, commit `6040962bed5cc68c5ad01234c38c08b8b2822068`, archive SHA-256
  `12fd0f8f63627c8ce7c8e8398c0dddbaa9e3c7bec9d9af9260f45447c4d56fae`.
- **BSD-3-Clause** (its LICENSE; relicensed from LGPL in 2021).
- Fetched and built by `kvazaar.sh` and linked statically into the library. Nothing of it is in this repository.
- x265 (GPL) was not considered: no GPL code here.
- Settings: preset `superfast`, every picture intra (period 1), no hash SEI, no AUD, 8-bit input. Up to 4 threads for
  pictures of 256x256 or more.
- kvazaar's API allows one encoder at a time, so a process-wide lock covers each picture.
- kvazaar codes in blocks of 8 and reads its input that far. The core therefore allocates each picture to a multiple of
  8, with the edge repeated into the padding. Before this fix, the address sanitizer caught kvazaar reading past a
  640x1386 picture.
- kvazaar has no NEON code: on arm64 it is plain C.

## Tests on computers

| Test | Where | Result (12 Dec) |
|---|---|---|
| `tools/hevcenc-test.sh`: the core encodes 11 pictures (icon 120x120 in NV12 and I420, poster 640x1386 video range, tile 512x512, noise, odd 75x51, 64x64 grey, 16x16, flat, quality 1.0 and 0.3). ffmpeg decodes each; the test checks size, IDR units, bits per pixel, the range ffmpeg reads, and PSNR of Y, U, V against bars about 3 dB under the measured values | CI (Linux, sanitizers), Mac | 228 checks pass on both, with identical numbers |
| the same with the core broken on purpose, 7 ways (U/V swapped, stride ignored, PPS dropped, lengths little-endian, range never full, quality scale reversed, V read from U) | CI, Mac | every one fails, as it must |
| `tools/ios27/hevcenc/mac-test.sh`: the library loaded and registered in a process, a compression session naming its ID, CMPhoto's property set applied at once, pictures through `VTCompressionSessionEncodeFrame`; checks that it says software, the format (`hvc1`, 3 parameter sets, 4-byte lengths, full range, colour, clean aperture for odd sizes), sync samples, ffmpeg decode PSNR; Main 10 refused | Mac (macOS 27.0.1) | 67 checks pass |

Measured on the Mac mini (Apple M-series; kvazaar without SIMD, as on the phone):

| Picture | Y / U / V PSNR | Size | Time |
|---|---|---|---|
| icon 120x120, quality 0.75 | 44.8 / 56.4 / 57.9 dB | 5.9 KB | 2 ms |
| poster 640x1386, 0.75 | 51.7 / 52.1 / 52.2 dB | 24.8 KB | 51 ms |
| tile 512x512, 0.75 | 54.0 / 52.6 / 52.8 dB | 2.8 KB | 15 ms |
| through VideoToolbox, 640x1386 | 50.6 / 48.0 / 48.1 dB | 61 KB | 36 ms |

The S9's Mongoose M3 and A55 cores, without SIMD in kvazaar, should be several times slower: a full-screen 1440x2960
snapshot perhaps 0.5–2 s. The probe measures this on the phone.

## The phone test (silent)

Nothing on the phone makes a sound, vibrates, lights the LED or opens the camera. The probe and PosterBoard write only
files.

Build: the root as usual (the step is on). It says
`97-hevc-enc: /usr/lib/hevcenc27.dylib built ... to be inserted into: videocodecd`. Nothing on the boot image's line.

1. Boot, and after the home screen is up, read the console. Expected, as soon as something encodes or decodes:
   `SCIONHEVC[<pid>]: in videocodecd: iOS's own software HEVC encoder (VCPHEVC) registered for 'hvc1' (0)`.
2. The probe, as a launchd job (from the console shell it cannot reach videocodecd; DEVSH.md):
   `launchctl bootstrap system /usr/local/share/scion/heicprobe.plist`, wait about 20 s, then read
   `/private/var/tmp/heicprobe.log` and run `launchctl bootout user/foreground/org.scion.heicprobe`.
   Expected:
   - `HEICPROBE: an 'hvc1' compression session: encoder ...hevc.vcp, software`;
   - `HEIC 512x512: written` and `HEIC 1440x2960: written`, each with a time;
   - `read back as public.heic, PSNR ... (bar 30): pass`;
   - finally `HEICPROBE: RESULT PASS`.
3. PosterBoard: open Settings > Wallpaper. The previews' backgrounds should be the wallpaper, not black, and PosterBoard logs
   no `-12782`.
4. chronod: after some minutes on the home screen, `/private/var/mobile/Library/chronod/icons` holds one `.heic` for each app,
   none of 0 bytes, and the log has no `CMPhotoCompressionSessionAddImage` with -12782.
5. Record: the probe's time per picture and PSNR, videocodecd's memory before and after (`ps -o rss`).

Variant (compare): `hevcenc=1`, kvazaar instead. The probe's compression session passes and its HEIC files fail.

**Safety stop:** if videocodecd crashes in a loop (`SCIONHEVC` lines repeating with new pids, or video playback broken),
boot with `hevcenc=0` (the library then does nothing) or rebuild with `ENABLE_HEVC_ENC=0`. Nothing persists: the
library writes no file and no setting.

## Unknowns

- PosterBoard's snapshots: not seen written yet (chronod's icons are; their encodes run in videocodecd).
- The time per full-screen picture on the S9, and whether a sequence of snapshots is too slow.
- 10-bit (HDR) pictures: kvazaar refuses them (Main 10); whether iOS's encoder writes them has not been tried.
- The MobileGestalt `HardwarePlatform` message seen in chronod's log is unrelated and unchanged.

## Stage 2 (design only): hardware HEVC encode on the Exynos MFC

Not written; it would be off by default behind its own switch. The Exynos 9810's MFC (VIDEO.md) also encodes HEVC. Once
its decode path (VIDEO.md) has passed on a phone for HEVC, an encoder could use the same parts (VIDEO.md, "Encode", has the
order of work and what is missing):

- **Kernel:** an encoder instance on `/dev/hakios-mfc`, reusing the decode path's firmware, power and clock handling
  unchanged: no regulator, clock-rate or thermal changes. A HEIC picture needs only a few things:
  - intra only, GOP size 1, frame rate control off, a fixed QP from the quality;
  - the sequence header (VPS/SPS/PPS) read once per session;
  - one picture at a time.
  The input is the client's IOSurface, checked as the decode path checks its output surfaces: in one piece below 4 GB,
  rows of the firmware's alignment, the planes large enough. The output is a kernel buffer copied out.
- **User space:** a second encoder in the same library, with its own ID (`org.scion.videoencoder.hevc.exynos-mfc`) and
  marked hardware (it is). It never takes Apple's ID or name. It would be registered before kvazaar, so VideoToolbox's
  order tries it first. Every reason it cannot take a picture is found at session start and answered with "could not find
  an encoder", so VideoToolbox goes on to kvazaar. Reasons include: no device, the size outside the block's limits, a
  format it cannot read, a surface that does not fit.
- **Switch:** the video codec block's one switch (VIDEO.md), with the encoder left out until its phone test passes. The test is the same probe, with the PSNR bar
  and the timings compared against kvazaar's.
- **Risks to settle first:** the MFC is shared with decode, so one encode must not stall a video's decode; and the
  firmware's encoder interface has no code in this repository to start from (VIDEO.md).
