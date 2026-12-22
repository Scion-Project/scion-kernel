# Hardware video on the Pixel 10 (the Tensor G5's Wave6)

Status (22 Dec 2026): **the Pixel 10 decodes and encodes nothing in hardware yet.** What is here is the ground under it,
written and tested on a computer, none of it run on a phone:

- one interface for a hardware video codec, which the Galaxy S9's block and this one are both written to;
- the codec's whole command protocol for H.264 and HEVC, decode and encode, against a model of its firmware;
- a kernel driver that powers the block, reads its status registers and powers it off, on request (`lga_vpu=`).

The driver publishes no device, so nothing in iOS can take it for a codec: all video stays in software. What stands
between this and a first picture is under "What blocks it". The Galaxy S9's codec is [VIDEO.md](VIDEO.md)'s.

## The hardware

One block, which Google calls "codec3p", decodes and encodes. It is a **Chips&Media Wave6**, run by firmware on a
processor inside it. No camera, display or GPU block is involved.

| Fact | Value | Source |
|---|---|---|
| Registers | `0x3f140000`, 0x8000 bytes | [DT], [G2] |
| Q-channel control (power handshake) | `0x3f171000`, 0x50 bytes; not mapped here | [DT], [G1] |
| Interrupt | GIC SPI 562 (0x232), level, high | [DT], [G2] |
| Power | the CPM's subsystem 2 (`sswrp_codec_3p_pd`) | [DT], [G2] |
| Clock | the subsystem's own; its rate is a request to the CPM (`codec_3p_pf_state_clk`), not made here | [DT] |
| IOMMU | `inf_smmu`, an SMMUv3 at `0x35100000`, **shared with UFS and others**; fourteen stream ids (`lga_vpu_streams`) | [DT], [G2] |
| Firmware's memory | `vpu_fw`, 2 MB at `0xa1000000`, kept out of the kernel's memory by the boot loader | [DT] |
| Firmware | `seurat.bin`, copied as it is to the start of that memory; at most 1 MB of code | [G2] |
| Instances | up to 32 | [G1] |
| Which Wave6 | **not known**: the block says it itself, once its firmware runs | [N] |

| Codec | Decode | Encode | Basis |
|---|---|---|---|
| H.264, HEVC; 8 bits (NV12) and 10 bits (P010) | 64x64 to 4096x4096 | 256x128 to 4096x4096 | [N]: what Wave6 cores do; the core's own feature word decides once it runs |
| VP9, AV1 | not written | not written | [G1]'s register map has a probability table and a segment map, which hint at both, but **no codec number for either is in a public source** |

Sources, all read as documentation; no code of any of them is here:

- [DT] the phone's stock device tree (Google's factory image CP3A.261005.005).
- [G1] Google's codec3p driver, GPL-2.0, in `github.com/azagramac/pixel10-kernel-aosp` at `6f689be7fa23`
  (its `wave6_regdefine.h` is LGPL-2.1 or BSD-3).
- [G2] the newer copy of it and `lga-vpu.dtsi`, in `github.com/GrapheneOS/kernel_pixel` at `a2ac95efc0e9`.
- [N] NXP's Wave6 driver for the i.MX95, GPL-2.0 or BSD-3, in `github.com/nxp-imx/linux-imx` at `95410b04686f`
  (`drivers/media/platform/chips-media/wave6`).

Google's kernel driver passes register values through from a closed library in user space, so it gives the addresses
and little of the meaning. The meaning is NXP's, of a sibling core with another firmware. **Until this has run on a Pixel
10, each field is an expectation**, and the model the tests run against was written from the same reading.

Where the two register maps differ, Google's address is used:

| What | Google's | NXP's |
|---|---|---|
| the block's own busy register | 0x7c | 0x70 is what NXP's name means: the command's busy register |
| the display buffer's three addresses (SET_DISP) | 0x310, 0x314, 0x318 | 0x30c, 0x310, 0x314 |
| the frames a decode gives back | a count at 0x3ac, then addresses from 0x3e8 | bit masks |
| the time stamps of a result | at other addresses | |
| scaler, sample aspect ratio, cycle limits | not there | there; not used here |

## The parts

| Part | Where | Test (CI) |
|---|---|---|
| The interface: what a block can do (a table), where a picture lies in a surface, a decoder's and an encoder's calls, the errors | `drivers/media/codec/hakios.vcodec.h` | `tools/vcodec-test.sh` |
| What a stream says of itself: H.264, HEVC, VP9 and AV1 headers, bounded on any input | `drivers/media/codec/hakios.vcodec_stream.h` | `tools/vcodec-stream-test.sh`, on the first bytes of thirteen streams made with ffmpeg |
| The Galaxy S9's decode session behind the interface | `drivers/media/mfc/hakios.mfc_vcodec.h` | `tools/mfc-vcodec-test.sh` |
| Wave6: the registers | `drivers/media/wave6/hakios.wave6_regs.h` | |
| Wave6: commands and answers, start, sleep, wake, interrupts, the block's own name | `hakios.wave6_cmd.h` | `tools/wave6-cmd-test.sh` |
| Wave6: a session's memory, and whether a file can be the firmware | `hakios.wave6_mem.h` | `tools/wave6-mem-test.sh` |
| Wave6: a decode session (parameter sets, access units, display order, frames held and given back, flush, a change of size, errors) | `hakios.wave6_dec.h` | `tools/wave6-dec-test.sh` |
| Wave6: an encode session (fixed quantiser, variable and constant bit rate, sync frames, a new bit rate in mid-stream) | `hakios.wave6_enc.h` | `tools/wave6-enc-test.sh` |
| The Tensor G5: addresses, limits, sizes | `drivers/media/lga/hakios.lga_vpu_hw.h` | `tools/lga-vpu-test.sh` |
| The Tensor G5: power, look, power off | `hakios.lga_vpu_seq.h`, driver `hakios.lga_vpu.c` | `tools/lga-vpu-test.sh` |

Each test also runs with one rule at a time broken on purpose, and every broken variant has to fail. The Wave6 tests run
against `tools/wave6/`, a model of the firmware.

The S9's kernel side for iOS 27 is in the fork (`bsd/dev/starlte_mfc_dec.c`) and still calls its session directly. The
adapter is ready for it; moving a decoder that ran right on a phone onto it is a change to make with that phone at hand.

Both blocks keep one rule set, though they differ underneath: the S9's decodes into the client's surfaces and leans on
them as references; the Wave6 keeps compressed references of its own and writes a plain copy into the client's surface,
which is free as soon as it is shown. Six 1920x1088 references take 19 MB for HEVC and 22 MB for H.264.

## The switch

`lga_vpu=`, off unless given, and it needs `lga_cpm=3` for anything past a refusal in the log:

| `lga_vpu=` | What it does |
|---|---|
| 1 | says the state of the codec's subsystem. Nothing switched |
| 2 | ... powers it, reads nine status registers, waits until the block is idle, powers it off. **Nothing is written to the block** |
| 3 | ... and reads `/fw/seurat.bin` on the root and says whether it can be the firmware. The file goes nowhere |

There is no version register to read before the firmware runs: the product and version are the firmware's own answer to
a question. So step 2 shows that the block has power and answers, not which Wave6 it is.

**The firmware is the user's own copy**: `seurat.bin` from the vendor firmware of the phone's own factory image, put at
`/fw/seurat.bin`. It is not in this repository and is not to be added.

## What blocks it

**1. The firmware's start goes through the secure side.** The block's processor runs from its own address 0. On the stock
phone a service inside Trusty puts the firmware there. Google's driver ([G1], [G2]) shows the exchange:

| | |
|---|---|
| Port | `com.android.trusty.pixel.codec3p` |
| Request 1, "protect" | 24 bytes, little-endian: command (u32) = 1, version (u32) = 0, the memory's physical address (u64), its size (u32), the file's size (u32) |
| Request 2, "unprotect" | 8 bytes: command (u32) = 2, version (u32) = 0 |
| Answer | 8 bytes: the command (u32), a result (u32), 0 for done. Google's driver waits up to 10 s |
| The arguments | address and size of the `vpu_fw` memory (the driver takes a buffer from the heap of that name, 1 MB in [G2], 2 MB in [G1]); the file's size as read |
| Before it | the file copied to the start of that memory, the cache written back, and the kernel's mapping of it **removed** (a stray read after the call would be an access to protected memory) |

By the comments in Google's own header, request 1 does three things: it **protects the memory** (the normal world loses
it), verifies the firmware, and **sets up the secure SMMU** for the codec. It does not start the processor: the driver
does that afterwards, with ordinary registers (`wave6_init()`). Request 2 undoes the first and third, and Google's driver
sends it before each reload; without it the memory stays protected, as far as can be told until the phone restarts. The
service itself is not public, so nothing more is known of what it does.

That is more than checking a signature, so **no code here makes this call**. Whether it may is the owner's decision, and
if it is made, the rules are: a step of its own (`lga_vpu=4`), off by default; only the `vpu_fw` memory and the
unmodified file; on any refusal, or no answer, the processor is not started, the memory is not touched again, and the
subsystem is powered down.

Google's newer driver can be built without the service (`CONFIG_VPU_SECURITY=n`): it then maps the firmware at address 0
through the ordinary SMMU. Whether a Pixel 10 as sold lets the codec run that way is not known.

**2. The codec's other memory goes through `inf_smmu`.** The scratch area, the stream, the references and the pictures are all
addresses behind that SMMU, whichever way the firmware starts. This kernel has no driver for it, storage uses the same one,
and how the boot loader leaves it is not known. A mistake there takes the root file system away. It needs its own driver, for
this block's fourteen stream ids only, written together with whoever owns storage's.

**3. The work area's size is a guess.** NXP's driver lists 512 KB to 1.5 MB by core; `lga_vpu_hw.h` takes the largest and says
`sized = false`. The block's own name settles it.

## What only a phone can say

In this order, each before the next:

1. `lga_cpm=3 lga_vpu=1`: the subsystem's state. Expected: a line with a state and nothing else.
2. `lga_cpm=3 lga_vpu=2`: do the registers answer with only the subsystem powered? Google's driver switches nothing else
   on, but a block without a clock can hang the bus, and the phone would restart. Expected: `the block answers, and its
   processor has not run`, then `powered off again`.
3. `lga_vpu=3` with the file in place: its size, and `can be the codec's firmware`.
4. How the boot loader leaves `inf_smmu`: bypassed, or with tables of its own for storage.
5. After a start: the block's name and version, its feature word, and whether the interrupt arrives as SPI 562.
6. Then the first H.264 sync frame, its picture's CRC against ffmpeg's, as the S9's self-test does it.

## Not here, on purpose

No protected (DRM) path: `W6_CREATE_PRIORITY`'s protected bit is never set, and no secure buffer is asked for. No rail or
regulator is written. No firmware is in the repository.
