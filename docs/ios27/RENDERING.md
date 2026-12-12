# iOS 27 on the Galaxy S9: what the compositor draws wrong, and why (17 November 2026)

The owner's report on 17 November, on the first test phone with CoreAnimation's Metal renderer as the compositor
([LIQUID-GLASS.md](LIQUID-GLASS.md)): "multitasking menu rendering is broken, wallpaper is black". This page takes that
report and the project's other open rendering problems ([INSTALL-S9.md](INSTALL-S9.md) "Known problems",
[UI-NIGHT-1114.md](UI-NIGHT-1114.md), [METAL.md](METAL.md)) one at a time: what is drawn, what should be, the cause with
how sure it is, what was changed, and what a phone must show to settle it. A cause is called **certain** only where a
console line or a picture shows it, **likely** where the evidence points at it without showing it, a **guess** otherwise.

The evidence is the test phones' console logs and screenshots of 9 to 17 November, read on the build machine; none of it
is in this repository. The 17 November boots of the first phone ran the Metal compositor (`sbgl=0`, `mtl2-clients`
"backboardd SBRendererService"), the bundle of 14 November (the frontend of [LIQUID-GLASS.md](LIQUID-GLASS.md) with
PanVK's null-vertex-shader fix) and `mtl2-env` `SWEET_MTL2_DEXR=1 SWEET_MTL2_FLUSH=2 STARBITE_DRM_LEAKS=0`, which is what the
root build's step `80-metal-ca.sh` writes. Nothing here was run on a phone by this work; the experiments that decide each
point are at the end.

## The defects

| What is seen | Compositor | Cause | How sure | Changed |
|---|---|---|---|---|
| App switcher: the background is black | Metal (OpenGL ES: no picture yet) | the reduced picture the switcher puts behind its cards is drawn into an extended-range IOSurface, and the plug-in refuses that command buffer | refusal: certain; that it is the background: likely | `frontend-dexr-surfaces.diff` |
| App switcher: the cards of apps opened earlier are blank white (icon and name only); the app just left is drawn | not Metal (a file read) | their saved snapshots are compressed files of decmpfs type 16, which this kernel cannot read | files and type: certain; that this blanks the cards: likely | the fork: a type 16 decompressor (`decmpfs_lz4=1`) |
| Home screen and lock screen wallpaper black | both | no poster ([METAL.md](METAL.md), [GPU-PATH.md](GPU-PATH.md)); with the stop-gap image installed both are drawn | certain | nothing new |
| Blur black (Control Centre, dock, folders) | Metal, without `SWEET_MTL2_DEXR=1` | metal2vulkan refuses CoreAnimation's variable-blur downsample, which samples an extended-range texture through a mip-filtered sampler | certain | none new: `SWEET_MTL2_DEXR=1` (on in the root build) is the answer and is drawn on 17 November |
| Lock screen clock an empty box | Metal, earlier configurations | the clock's glass goes through the same blur | guess | not reproduced on 17 November: the clock is drawn |
| No-copy buffers refused, 10 to 30 a boot in backboardd | Metal | the kernel's StarbiteMali importHost cannot wire CoreAnimation's read-only shared memory for writing or reading; PanVK's vkAllocateMemory then returns `VK_ERROR_INVALID_EXTERNAL_HANDLE`, which metal2vulkan reports as `NotRepresentable` | refusal and cause: certain; not the cause of the switcher's black cards | `frontend-nocopy-readonly.diff` (PR 386, merged): read-only ranges are copied, not refused |
| A start-up command buffer refused at `generateMipmapsForTexture` | Metal | metal2vulkan has no mipmap generation | certain | nothing: seen once a boot, on CoreAnimation's start-up textures, with no visible effect known |

### The app switcher's background

**Seen.** Every screenshot of the switcher on 17 November, on the image of 13 November and on the day's kernel alike: the
background is black where iOS shows the blurred home screen and wallpaper. With only Settings opened since the boot its card
is drawn; with apps the owner had opened earlier (Settings, Games and a third), their cards are white (next section). A frame
taken while the switcher opened shows the cards over a blurred home screen: the live blur works, the settled picture does not.

**The console.** The owner swiped up from the bottom edge of Settings at 18:03:17 (the touch from (799, 2948) to (813, 2563)
in panel pixels) and then swiped cards away. The plug-in's lines at that moment, in this order:

    native-metal: texture memory fmt 554 usage 0x5 storage 0 type 2 207x426 mips 1
    native-metal: command buffer refused: setRenderPipelineState: render pipeline: Invalid(Invalid { call: "set_render_pipeline_state", problem: Draw(AttachmentFormat(Color(0))) })

Format 554 is BGR10_XR (extended-range sRGB, 10 bits a channel in 32 bits); the texture is a render target over an IOSurface
("memory", storage 0) a quarter of the 828 x 1702 canvas in each direction. The same pair is in the boot before it (one
refusal at 17:54:47, when the switcher was opened, and one at 18:01:16) and in the first phone's own `mtl2.log` at 207 x 448
(the quarter of the 1792-row canvas). Each of those boots has one or two, the first at the moment the switcher opened, also
in the boot where the Settings card was drawn (18:14:34, the switcher opened at 18:14:32). Boots
of 10 and 12 November (two phones) show the same refusal right after a full-size 828 x 1792 BGR10_XR surface target was made,
up to eight times a boot.

**Why it is refused (certain).** `SWEET_MTL2_DEXR=1` ([METAL.md](METAL.md), `frontend-dexr` (a frontend change, in `tools/ios27/metal2` since 11 Dec)) holds the
extended-range formats (552 to 555) of textures that live in device memory as RGBA16Float, so that the blur can sample
them, and it rewrites **every** render pipeline's color attachments of those formats to RGBA16Float to match. A texture
over an IOSurface or a buffer cannot be held so (its bytes are the surface's) and keeps format 554. A pipeline made for a
BGR10_XR target is then an 8-byte RGBA16Float color drawn into a 4-byte BGR10_XR attachment, which metal2vulkan refuses
(`render.rs`, `check_pipeline`: a placed color whose format differs and has no view of the attachment's size), and a
refusal drops the whole command buffer.

**What the refused buffer drew (likely).** The quarter-size extended-range surface is made each time the switcher opens,
whether or not its cards are drawn, and right after the refusal the same surface is made a texture to be sampled (`usage
0x1`, same size): a reduced picture of what lies behind the switcher, drawn once and then blurred and shown behind the
cards. Its command buffer is dropped, so the background has nothing in it: black. Not seen directly; experiment E2 decides.
(On 17 November the stop-gap wallpaper of `sbwall.m` is on the home screen window, so a drawn background would show it.)

**Changed.** `frontend-dexr-surfaces` (a frontend change, in `tools/ios27/metal2` since 11 Dec; until then applied by
`mk-bundle27.sh` after the four before it): a render encoder notes which of its pass's color textures kept an extended-range format; when a pipeline whose
colors `SWEET_MTL2_DEXR` rewrote is set in such a pass, the plug-in uses the same pipeline made again from its descriptor with
those colors as the descriptor asked (made at the first such draw, kept on the pipeline, one compile, which the pipeline
cache keeps). Device-memory targets keep the RGBA16Float pipelines, so the blur stays as it is. Without
`SWEET_MTL2_DEXR=1` nothing changes (no pipeline is rewritten, so none is made again). The console line the first eight
times: `native-metal: render pipeline made again with colors 0x1 in their extended-range format (a pass over a surface)`;
a refusal of the remade pipeline is a `native-metal: render pipeline with colors ... refused` line and the command buffer is
refused as before.

What it does not do: a pass that mixes a held and an unheld extended-range color is drawn with each as its own texture
holds it (the mask is per color, so that works); a pipeline that gets functions added after it was made
(`addRenderPipelineFunctionsWithDescriptor`) is made again without them (not seen with CoreAnimation).

### The switcher's background if E2 leaves it black

**The other explanation: there is no wallpaper.** PosterBoard has never made a poster on this port (no poster extension is started;
the wallpaper picker fails, [UI-NIGHT-1114.md](UI-NIGHT-1114.md)), so the windows that should hold the wallpaper hold nothing.
What the home and lock screens show is the stop-gap of `tools/ios27/metal/sbwall.m`: an image added as a layer to
SpringBoard's `SBHomeScreenWindow` (under the icons) and `_SBWallpaperSecureWindow` (the lock screen), the two windows of its
default list; its console lines of 17 November list fourteen SpringBoard windows and name those two. The switcher is
`SBMainSwitcherWindow`; while it is up the home screen window is not shown, and nothing under the cards has the image. A
frame taken while the switcher opened showed a blurred home screen behind the cards, so blur itself works there; the black
comes once the switcher has settled.

If E2 shows the background still black with no refusal, this is the cause. **Not changed.** Putting the stop-gap image under the switcher window too (`/private/var/local/sbwallpaper-windows` =
`Wallpaper:top HomeScreen:bottom MainSwitcher:bottom`, no code) would be a fallback, not a fix: the switcher window also
carries apps as they open and close, so the image could hide the home screen during those animations. It is experiment E4
below, to run only after E1 says the background is black under OpenGL ES as well. The fix is a real poster.

### The switcher's white cards

**Seen.** The cards of apps opened in an earlier session are white with the app's icon and name; the card of the app just
left (Settings, in a fresh boot) is drawn.

**Likely cause: the saved snapshots cannot be read.** The kernel logs `decmpfs ... tried to access a compressed file of
unregistered type 16` (the path is redacted) 67 to 185 times a boot. They cluster where the switcher shows saved snapshots:
46 in the eight seconds the owner's switcher was up (18:03:17 to 18:03:25), 26 in the minute of another boot's switcher with
white cards, and 4 when only the fresh Settings card was shown. iOS keeps an app's snapshots as files; files that were
compressed in place (the decmpfs header in an extended attribute) can be read on this kernel only if it has a decompressor
of their type, and the iOS 27 kernel registers type 1 alone ([METAL.md](METAL.md) saw the same for nine SplashBoard images of
the restore image). The card of the app just left comes from the snapshot in memory, not from the file.

**The files (certain).** A copy of the first phone's root pulled on 17 November, mounted read-only on the build machine:
the run-time-written areas that could be read (`/private/var`, without two system container folders that need root to
read) hold 16 compressed files, all of decmpfs type 16, all `.ktx` snapshots (4 under SpringBoard's
`Library/SplashBoard/Snapshots`, 12 in apps' data containers); the system part of the root holds none (the root build copies
the restore image's files through macOS, which reads them decompressed, onto an HFS volume that keeps them so). On this
kernel `bsd/kern/decmpfs.c` registers type 1 alone (`decmpfs_init()`); on Apple's systems a closed kernel extension
registers every other type.

**Type 16 (inferred from the files, checked by decoding them).** The decmpfs attribute is the 16-byte header only; the data
is in the resource fork: a table of n + 1 little-endian 32-bit offsets (n = the size in 64 KiB chunks, rounded up; the first
entry is the table's own length, the last the fork's length), then the chunks, each a stream of Apple's LZ4 framing (`bv41`
blocks: decoded size, encoded size, an LZ4 block; `bv4-`: stored bytes; `bv4$`: the end), decoding to 64 KiB, the last chunk
to what remains. Decoded so, each of the 16 files equals the file as macOS reads it, byte for byte.

**Changed (the xnu fork).** `bsd/kern/decmpfs_lz4.c` registers a decompressor for type 16 with the boot argument
`decmpfs_lz4=1` (off by default): it checks the table against the file's size and its fork's length, decodes only the
chunks a read needs, and refuses (with a console line, `decmpfs lz4: ... refused`) anything that does not fit exactly; the
LZ4 block decoder is written from the public block format, every length and offset checked. Its host test
(`bsd/kern/decmpfs_lz4_test.c`, address and undefined-behaviour sanitizers) decodes libcompression's own LZ4 streams of
known content exactly, refuses every truncation and corrupted table, keeps 20,000 corrupted chunks in bounds, and matches
macOS on the 16 real files. `decmpfs_path=1` (also off by default) prints the path of each of the first 64 reads of a type no
decompressor reads, to find any other such file. Not run on a phone: E6 below.



The blur of iOS 27's materials is drawn by CoreAnimation's variable-blur shaders. Without `SWEET_MTL2_DEXR=1` each command
buffer that uses the downsample is refused:
`indexed draw: Unsupported(... feature: Format, needs: NotImplemented ... variable_blur_clamp_downsample_frag_lph ...)`
(54 lines in three logs of 9 and 10 November, before the variable existed or with it off) and once the glass background
(`glass_background_cr_lph`, two lines in a rotation test of 12 November with it off). With `SWEET_MTL2_DEXR=1`, which the
root build has written since then, none of these lines is in any log and Control Centre's blur is drawn (screenshot of 17
November). The empty clock box of [INSTALL-S9.md](INSTALL-S9.md) was not seen on 17 November (the lock screen showed the
time); that it came from the same refusal is a guess, which E3 tests.

### No-copy buffers

Every Metal boot logged 10 to 30 `no-copy buffer refused: ... HostMemory, needs: NotRepresentable` in backboardd (1,791 lines in
60 logs). metal2vulkan imports the caller's pages through `VK_EXT_external_memory_host`, which PanVK implements with
StarbiteMali's IMPORT_HOST (`iokit/Kernel/arm/StarbiteMali.cpp`, `importHost()`: wire for writing, else for reading, else
refuse). What the refusals were, as found on 18 November:

- Not the length. PR 383 rounded the length and was closed: it was a no-op, since metal2vulkan's `import_window()` already
  rounds to 16 KiB.
- Not metal2vulkan's `refuse_unwritable`: that is an empty stub on iOS.
- The kernel. `importHost()` cannot wire CoreAnimation's read-only shared memory (VM tag 51, protection 1/1, share mode 5)
  either for writing or for reading. PanVK's `vkAllocateMemory` then returns `VK_ERROR_INVALID_EXTERNAL_HANDLE`, which
  metal2vulkan reports as `NotRepresentable`.

The fix is PR 386 (merged). `frontend-nocopy-readonly.diff` copies read-only, never-writable ranges into a buffer instead of
refusing them. Only those ranges are copied, so the copy cannot diverge from a write by the caller. `SWEET_MTL2_NOCOPY_RO=0`
turns it off. On phone 1: 0 refusals, 8 copies at unlock.

The black app-switcher cards are not caused by these refusals: the switcher is still black with 0 refusals. Their cause is
still open (see the first table).

## The refusals, all logs

Every distinct refusal of the Metal plug-in in the test phones' logs of 9 to 17 November (114 logs; the plug-in prints only
the first 64 problem lines of a process, so the counts are a floor):

| Refusal | Lines | Logs | Feature that uses it | Status |
|---|---|---|---|---|
| no-copy buffer: `HostMemory`, `NotRepresentable` | 1,791 (and about 14,600 more in the trace lines of five stress runs) | 60 | images given to the render server as memory (likely) | fixed (PR 386); not the switcher cause |
| texture over IOSurface: `BufferTexture(RowPitch ...)` | 180 | 3 | the display surfaces asked for turned (landscape) | fixed 12 November ([METAL-ROTATION.md](METAL-ROTATION.md)) |
| `variable_blur_clamp_downsample_frag_lph`: `Format`, `NotImplemented` | 54 | 3 | the blur of every material | answered by `SWEET_MTL2_DEXR=1` |
| `setRenderPipelineState`: `AttachmentFormat(Color(0))` | 46 | 10 | drawing into BGR10_XR surfaces: the switcher's reduced background (likely), full-size ones on 10 and 12 November | `frontend-dexr-surfaces.diff` |
| `generateMipmapsForTexture`: `MipmapGeneration`, `NotImplemented` | 4 | 4 | CoreAnimation's start-up textures (776 x 24, 10 levels) | none needed so far |
| `glass_background_cr_lph`: `Format`, `NotImplemented` | 2 | 1 | glass, with `SWEET_MTL2_DEXR` off | answered by `SWEET_MTL2_DEXR=1` |
| texture: `OutOfMemory(Device)` | 3 | 2 | GPU memory at the cap | [UI-NIGHT-1114.md](UI-NIGHT-1114.md) |

## What the plug-in does not implement, and what each costs

- **Sampling an extended-range texture with mipmaps or two filters** (metal2vulkan holds BGR10_XR and BGRA10_XR as packed
  integers): blur black. `SWEET_MTL2_DEXR=1` holds device-memory ones as RGBA16Float; a surface-backed one cannot be held
  so, and is drawn into through a pipeline of its own format (`frontend-dexr-surfaces.diff`); sampled with mipmaps it would
  still be refused (not seen).
- **Host-memory import that the kernel cannot wire**: a nil no-copy buffer. Read-only ranges are now copied (PR 386, see
  No-copy buffers); writable ones that cannot be wired are still refused.
- **Mipmap generation** (`generateMipmapsForTexture`): the command buffer is refused; seen only at start-up.
- **Device-side**: PanVK on the Mali-G72 (Bifrost v6) is marked broken upstream and is opened with
  `PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1` and `MESA_VK_VERSION_OVERRIDE=1.2` (`HotMetal2.mm`). Mesa 26.2.6's PanVK reports for
  this architecture no geometry or tessellation shaders, no `multiDrawIndirect`, no `shaderFloat16` (half-precision shaders
  run at 32 bits) and no `shaderClipDistance`, and does report independent blending, dual-source blending, logic ops,
  `fragmentStoresAndAtomics`, `VK_EXT_external_memory_host` and timeline semaphores (`panvk_vX_physical_device.c`).
  No refusal in the logs names a missing device feature; all of them are the runtime's own gaps above.

## The kernel's read-only GPU mapping (xnu draft PR 29) and these paths

The fork's draft PR 29 maps client pages that the client may only read (IMPORT_HOST's fallback to wiring for reading, and
surfaces `SweetSurface.cpp` wrapped `kIODirectionOut`) read-only for the GPU, and frees a closed buffer's pages only after
the chains that could reach it. For the paths studied here, nothing has the GPU write memory the client mapped read-only:

- the switcher's snapshots and the display's swap surfaces are surfaces the kernel allocated (written by the GPU, writable);
- the wallpaper (the stop-gap image, or a poster's) and the icons reach the render server as images it samples; a wrapped
  surface over memory that cannot be wired for writing (an image mapped from a file) is only sampled, and memory that cannot
  be wired at all is copied (`sweet_surface_wrap_memory()`), into a kernel buffer that is writable;
- blur and glass work in device memory of the plug-in's own;
- RenderBox's drawables (`newTextureWithBytesNoCopy`) are render targets over memory their caller allocated writable, which
  wires for writing as before;
- the no-copy buffers refused above were the read-only ones; PR 386 copies those instead of refusing them (No-copy buffers).

The one case the PR itself names is a range that spans writable and read-only pages: it is mapped read-only as a whole.
None was identified here; the PR's line `STARLTE GPU USER: a chain wrote GPU address ..., in N pages NAME[PID] imported
that it may only read` shows one if it happens, and the experiments below grep for it.

## Experiments for the phone

Each one is a boot or a bundle swap, and one picture decides it. In each: open Settings, swipe up from the bottom edge and
hold (the switcher), take a screenshot; then a screenshot of the lock screen and of Control Centre. Lines to look for:
`AttachmentFormat`, `fmt 554`, `made again with colors`, `no-copy memory`, `variable_blur`, `STARLTE GPU USER`.

| | What | Outcome and meaning |
|---|---|---|
| E1 | the OpenGL ES compositor, nothing else changed | background drawn: the black is the Metal path's; white cards under OpenGL ES too: the cards are not the Metal path's (E5) |
| E2 | the bundle with `frontend-dexr-surfaces.diff` (Metal compositor) | `made again with colors 0x1`, no `AttachmentFormat`, the blurred home screen and wallpaper behind the cards: fixed; still black with no refusal: the background is the missing wallpaper (E4) |
| E3 | the old bundle, `SWEET_MTL2_DEXR=0` (control; that bundle takes it as the boot argument `m2e_SWEET_MTL2_DEXR=0`) | cards drawn, `variable_blur` refusals, blur black, clock box empty: both what the variable is for and its flaw confirmed |
| E4 | only if E2's background stays black with no refusal: `sbwallpaper-windows` with `MainSwitcher:bottom` | image behind the cards: the cause is the missing poster; icons vanishing while an app opens or closes: that fallback is not acceptable |
| E5 | done on the build machine, no boot: the census above | type 16, all snapshots |
| E6 | the kernel with `decmpfs_lz4=1 decmpfs_path=1`: open three apps, then the switcher | `decmpfs: type 16 ... registered`, no `unregistered type 16` and no `decmpfs lz4: ... refused` line, every card with its app's picture: fixed; any `decmpfs: a compressed file of type N` line names a file of another type still unread |

## Plug-in work on the build machine that is not in this repository

The bundle the first phone runs was built from a working tree of 12 November whose frontend has, beside what
`tools/ios27/metal2` and its patches hold: boot arguments `m2e_NAME=VALUE` that set `NAME` in the plug-in's environment after
`mtl2-env` (one boot image can try `m2e_SWEET_MTL2_DEXR=0`, E3, with no change to the root; the repository's frontend does
not read them, so a bundle built from it ignores such arguments); the telemetry rows as console lines
(`SWEET_MTL2_TELEMETRY=1`), a per-commit list of passes (`SWEET_MTL2_PASSES=1`), and the runtime's own first messages and
work counts (`nmb_take_message`, `nmb_device_work_counts_text` in the bridge, and counters of why a draw began a new render
pass instance in metal2vulkan's `render.rs`). PanVK's half of `sgu_pipe` (`STARBITE_PANVK_PIPE=1`) is in no repository
either ([LIQUID-GLASS.md](LIQUID-GLASS.md) says so). The bridge library of that tree is otherwise the repository's patches
0001-0016 and 0100-0102 over metal2vulkan 720ef1ce, checked file by file; the bundle built for E2 links it.

## Not done

- The switcher's white cards: the type 16 decompressor is built and tested on a Mac, not yet on a phone (E6).
- A real wallpaper needs a poster: the wallpaper picker ([UI-NIGHT-1114.md](UI-NIGHT-1114.md)) is the way to one.
- What the no-copy copies cost, if anything (8 copies at unlock on phone 1; no picture yet shows a difference).
- Mipmap generation in the plug-in (none needed so far).
- Nothing on this page was run on a phone.
