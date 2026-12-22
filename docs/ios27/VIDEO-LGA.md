# Hardware video on the Pixel 10 (the Tensor G5's Wave6)

Status (22 Dec 2026): **the Pixel 10 decodes and encodes nothing in hardware yet.** What is here is the ground under it,
written and tested on a computer, none of it run on a phone:

- one interface for a hardware video codec, which the Galaxy S9's block and this one are both written to;
- the codec's whole command protocol for H.264 and HEVC, decode and encode, against a model of its firmware;
- a kernel driver that powers the block, reads its status registers and powers it off, on request (`lga_vpu=`), and, on a
  further request, has the phone's own firmware checked by the secure side and gives it back. It never starts the codec.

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
| The Tensor G5: the two requests to the secure side, and the list that lets out nothing else | `hakios.lga_vpu_ta.h` | `tools/lga-vpu-fw-test.sh` |
| The Tensor G5: whether the phone's device tree keeps the firmware's memory apart | `hakios.lga_vpu_tree.h` | the same |
| The Tensor G5: the firmware placed, handed over, taken back; who has the memory after which answer | `hakios.lga_vpu_fw.h`, driver `hakios.lga_vpu_service.c` | the same |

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
| 4 | ... and hands that file to the secure side, which checks its signature, and takes it back. Needs `trusty=2` too. **A run of this step on a phone needs the owner's go, each time.** The codec is not started |

There is no version register to read before the firmware runs: the product and version are the firmware's own answer to
a question. So step 2 shows that the block has power and answers, not which Wave6 it is.

**The firmware is the user's own copy**: `seurat.bin` from the vendor firmware of the phone's own factory image, put at
`/fw/seurat.bin`. It is not in this repository and is not to be added.

## What blocks it

**1. The firmware goes through the secure side.** The block's processor runs from its own address 0. On the stock phone a
service inside Trusty puts the firmware there. That exchange is written, and is the next section; whether a Pixel 10 takes it
from this kernel, only a phone can say.

**2. The codec's other memory goes through `inf_smmu`.** The scratch area, the stream, the references and the pictures are all
addresses behind that SMMU, whichever way the firmware starts. This kernel has no driver for it, storage uses the same one,
and how the boot loader leaves it is not known. A mistake there takes the root file system away. The design is
in a section of its own, below.

**3. The work area's size is a guess.** NXP's driver lists 512 KB to 1.5 MB by core; `lga_vpu_hw.h` takes the largest and says
`sized = false`. The block's own name settles it.

## The firmware and the secure side (`lga_vpu=4`)

It is the exchange the stock kernel makes with the same file. The image is the phone's own `seurat.bin`, not changed in any way;
its signature is checked by the secure side as always, and a refusal is the end of it.

| | | Source |
|---|---|---|
| Port | `com.android.trusty.pixel.codec3p`, over the kernel's Trusty link (`trusty=2`) | [G1], [G2] `codec3p_secure.h` |
| Request 1, "protect" | 24 bytes, little-endian: command (u32) = 1, version (u32) = 0, the memory's physical address (u64) = `0xa1000000`, its size (u32) = `0x200000`, the file's size (u32) | the layout: [G1], [G2]; the address and size: [DT] `vpu_fw@a1000000`; the file's size as read |
| Request 2, "unprotect" | 8 bytes: command (u32) = 2, version (u32) = 0 | [G1], [G2] |
| Answer | 8 bytes: the command (u32), a result (u32), 0 for done. Waited for up to 10 s | [G1], [G2] `vpu_secure.c` |

By the comments in Google's own header, request 1 **protects the memory** (the normal world loses it), verifies the firmware, and
**sets up the secure SMMU** for the codec. Request 2 undoes the first and third. Neither starts the processor: Google's driver
does that afterwards, with ordinary registers. The service itself is not public, so nothing more is known of what it does.
[G1] gives a 2 MB size and [G2] 1 MB; this kernel gives the whole reservation, as [G1] does. A service that wants 1 MB
would refuse, and the log has its answer.

**The memory** is `vpu_fw`, 2 MB at `0xa1000000`, and it has to be carved out of everything else:

- The address and the size are constants. The boot loader's device tree has to hold exactly that reservation, with none
  overlapping it, and no page of it may be memory this kernel gives out; or nothing is done. No argument changes either.
- The stock tree does not mark it "no-map", so our shim maps it with the rest of the RAM while it runs. Before and after the
  copy the kernel writes back and drops every cache line of it, and it takes its own mapping away before request 1.
- Nobody else here uses it. The shim gives out no reserved memory, and the kernel's window is chosen from what is left. The loader
  is *linked* for `0xa1000000` (the S9's loader has its image there), but on this phone the shim finds that address
  reserved and puts it elsewhere. If a tree ever came without the reservation, the step would refuse for that reason.

**What is sent, and when** (`lga_vpu_fw_hand_over()`):

1. The file, the tree and the kernel's memory are checked.
2. The codec is powered, found idle and never started, and powered **off**. It stays off: Google's driver too sends both requests
   before it powers the codec.
3. The channel is opened; the file is copied, zeros after it; the mapping goes.
4. Request 1. Its bytes pass a list just before they leave: these two requests, this address, this size, a possible file
   size, and nothing else.
5. Only if request 1 was accepted: request 2, and the memory is the kernel's again.

**If it is refused**, or there is no answer in ten seconds, or one that is not understood, to either request: nothing more is
sent, the codec stays without power, and those 2 MB count as gone until the phone restarts. The kernel does not touch them
again, because an access to memory the secure side has taken is an error a kernel dies of. The log then has the reason and
the answer's two words. Nothing else of the phone depends on that memory. What the service leaves behind in that case
cannot be seen from here; a restart is expected to clear it.

The one exception to "without power": a codec that says it is busy when nothing has started it (step 2). It keeps its power
and the step stops there, before any request, since cutting a busy block off can hang the bus that storage uses.

Google's newer driver can be built without the service (`CONFIG_VPU_SECURITY=n`): it then maps the firmware at address 0
through the ordinary SMMU. Whether a Pixel 10 as sold lets the codec run that way is not known.

**Why it stops short of starting the codec**: the start command names a scratch area in ordinary memory, which the codec
reaches through the SMMU of the next section, and nobody knows yet what that lets through.

## The SMMU it shares with storage: a design

Facts and a plan. **No code here reads or writes `inf_smmu`**, and none should write it before the phone has said how the
boot loader leaves it.

What is known:

| Fact | Source |
|---|---|
| One SMMUv3, registers `0x35100000`, 0x40000 bytes, "dma-coherent" (its own table reads are coherent with the processors' caches), stream ids of at most 16 bits | [DT] |
| Its users: UFS (stream `0x8100`, marked "iommu-idmapped"), the PCIe port at `0x3c500000` (`0x8000`, marked the same), four general DMA engines (`0x8200` to `0x8203`), the memory compressor (`0x8300`), the 2D block (`0x8501`), the camera's blocks (`0x87xx`, `0x88xx`, `0x8cxx` to `0x8fxx`), and the codec (`0x89xx`) | [DT] |
| Nobody else has a stream in `0x8900` to `0x89ff` | [DT] |
| Google's boot loader hands over at EL2, and what Android has there (pKVM) is part of the kernel this one replaces: no hypervisor of Google's is left in front of these registers | `socs/lga/README.md` |
| This kernel's UFS driver gives the host physical addresses and says nothing to the SMMU. So for stream `0x8100` it relies on either a bypass or a 1:1 table, left by the boot loader | `drivers/storage/ufs/host/hakios.ufshc.c` |

What an SMMUv3 is made of (Arm IHI 0070): **one** stream table, found by `STRTAB_BASE` and `STRTAB_BASE_CFG`, for all the
streams of the non-secure side; one command queue; and one switch, `CR0.SMMUEN`. Off, `GBPA` decides for every stream at
once: pass, or refuse. On, a stream's 64-byte entry says refuse, pass or translate. The table's address can only be
changed while the switch is off. The secure side has a table and a switch of its own, which is what request 1 above sets
up; ours cannot see it.

**What state the boot loader leaves it in for the codec's streams: not known**, from any source here. There are four cases, told
apart by reading `CR0`, `CR0ACK`, `GBPA` and, if it is on, the table's address and two entries (`0x8100`'s and one of the codec's):

| Found | The codec's streams | What could be done |
|---|---|---|
| A. Off, `GBPA` passes | pass: the codec's addresses are physical ones | No SMMU work is needed for a first picture. But nothing then confines the codec: a wrong address in a command, or a hostile stream that gets the better of the firmware, reads or writes any memory, the kernel's and storage's buffers included. Good for one test clip of our own, not for the web |
| B. On, the codec's entries pass | as A | as A, and C's plan is open |
| C. On, the codec's entries refuse, or are not there | every access is refused, and recorded if the event queue is on | the codec's own entries, below |
| D. Off, `GBPA` refuses | refused, and so is storage | cannot be while UFS works |

**Can the codec have a translation of its own without touching UFS's stream?** In B and C, yes as far as the architecture
goes. A two-level table is split by the id's upper bits; with the usual split of 8, `0x8900` to `0x89ff` is one first-level
descriptor, which only the codec uses, and UFS's is another (`0x81`). In a one-level table the entries are 64 bytes each and
apart. The writes would be:

1. A page table for the codec alone, in our memory, with only its buffers in it.
2. A second-level table (or the fourteen entries) with every entry refusing, then the codec's fourteen pointing at that page table.
3. The one first-level descriptor `0x89`, a single 8-byte store.
4. On the shared command queue: "forget the entry" for those fourteen streams, then a sync, then "forget the translations"
   for the codec's address space number only.

In A it is **not** possible without touching storage. To translate anything the SMMU has to be switched on for everybody, so there
would first have to be a whole table of ours in which `0x8100`, `0x8000`, `0x82xx` and `0x8300` pass, written before the switch, with UFS
idle, and with the attributes of the accesses (cacheable, shareable) as `GBPA` gives them today: UFS here relies on coherent DMA.

What could go wrong for storage, worst first:

| Mistake | What storage sees |
|---|---|
| The switch turned on over a table where `0x8100` is missing or refuses | every UFS transfer fails at once; the root is gone, and nothing can be logged to it |
| The switch turned off to change the table's address | UFS runs through `GBPA` meanwhile: refused, or passed with other attributes. With coherency lost, reads return **old data without an error**, which a file system then writes back. This is the case that can damage a disk, not just stop the phone |
| The boot loader's table lies in memory it has since given away, and this kernel uses it for something else | the entry of `0x8100` changes to anything at any time. It has to be checked before anything is done, video or not: the table's address against this kernel's memory |
| A wrong command, or a wrong producer index, on the shared queue | the queue stops with an error, and from then on no entry can be forgotten for anybody |
| "Forget everything" used instead of the codec's own | slower for a moment, not wrong |
| Two drivers that both write the queue | lost commands. So there is **one** SMMU driver, with a lock, and the codec asks it |
| The codec powered off with accesses under way | the bus, and with it storage, can hang: `lga_vpu_look()` and the start step leave a busy block powered for this reason |

The plan, each step a change of its own, with the phone's answer before the next:

1. Read only: `CR0`, `CR0ACK`, `CR1`, `GBPA`, `IDR0`, `IDR1`, `STRTAB_BASE`, `STRTAB_BASE_CFG`, the queue's two indices, and from the table the
   entries of `0x8100` and `0x8940`. The USB driver does the first three with its own SMMU already (`lga_usb_smmu_does()`).
2. A driver in `drivers/iommu`, owned with storage's: the table's and the entries' arithmetic in plain C, tested against a model
   that has a UFS stream running and fails if that stream's entry, its attributes or its answers ever change.
3. In B or C: the codec's entries as above. In A: a first test with physical addresses and our own clip; the switch only after a full
   backup of the phone, first on a boot whose root is in memory with UFS never started, then with UFS mounted read-only.
4. Only then a session, and a device that iOS can see.

## What only a phone can say

In this order, each before the next:

1. `lga_cpm=3 lga_vpu=1`: the subsystem's state. Expected: a line with a state and nothing else.
2. `lga_cpm=3 lga_vpu=2`: do the registers answer with only the subsystem powered? Google's driver switches nothing else
   on, but a block without a clock can hang the bus, and the phone would restart. Expected: `the block answers, and its
   processor has not run`, then `powered off again`.
3. `lga_vpu=3` with the file in place: its size, and `can be the codec's firmware`.
4. With the owner's go, `trusty=2 lga_cpm=3 lga_vpu=4`. Expected: `the codec's service accepts the firmware`, then `the firmware's
   memory is back`. Anything else is the answer to keep: restart the phone after it.
5. How the boot loader leaves `inf_smmu`: bypassed, or with tables of its own for storage.
6. After a start: the block's name and version, its feature word, and whether the interrupt arrives as SPI 562.
7. Then the first H.264 sync frame, its picture's CRC against ffmpeg's, as the S9's self-test does it.

## Not here, on purpose

No protected (DRM) path: `W6_CREATE_PRIORITY`'s protected bit is never set, and no secure buffer is asked for. No rail or
regulator is written. No firmware is in the repository.
