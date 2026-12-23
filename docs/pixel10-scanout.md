# The Pixel 10's home screen at 120 Hz: finished surfaces shown as they are

Today every finished frame is copied by the CPU into the panel's buffer: 1080 x 2424 x 4 bytes, 10.5 MB, and 1.26 GB a second at 120 Hz.
This page says how a frame travels, what the display controller of the Pixel 10 (`frankel`, Tensor G5) can do instead, and what was written
so that it reads iOS's own surface ("direct scan-out"). **None of it has run on a phone. It is off unless a boot argument asks for it.**

## How a frame travels today

| Step | Where | What |
|---|---|---|
| 1 | backboardd, CoreAnimation | draws into one of two surfaces in turn, by the GPU or the CPU, and calls `SwapEnd` with a record: the surfaces' numbers, their rectangles |
| 2 | `AppleCLCD::swap()` (the fork's `SweetFramebuffer.cpp`) | keeps the record as the next frame. While the GPU is used, waits at most 250 ms for the frame before to be taken (fork PR 211) |
| 3 | `hakios.disp_core.c`, `pace()` | looks at the controller about once a refresh, just after the panel's pulse; starts the frame that is due; then tells the display service |
| 4 | `AppleCLCD::vsyncFired()` | if every surface is drawn (`hakios_pvr_drawn`) and the last buffer is on its way: copies the frame row by row into the one of two buffers that is not shown |
| 5 | `hakios_disp_present(phys)` | writes that buffer's address into the layer (`dc9x00_show`) |
| 6 | the next `pace()` | starts the frame: the controller reads the buffer and sends it over DSI. The panel keeps its own picture |

So a frame costs the copy, and it is shown one refresh after it was copied. A surface that the GPU finishes just after step 3 waits for the next one.

## What the controller can do

| Question | Answer | How sure |
|---|---|---|
| Layers | 8 at the first front end, more at the second. The boot loader leaves one on; this kernel takes that one over and turns no other on | the registers: certain (Google's public driver). What the boot loader leaves: for the phone to say |
| A layer's memory | **one** start address of 40 bits and a row length: no list of pieces | certain |
| Format | the boot loader's, 32 bits a pixel, linear. iOS's surfaces are BGRA; the driver refuses when the layer's order is another | the check: certain |
| Compression | the controller has a decoder for its own format; the GPU driver here draws linear surfaces, so it is not used | certain |
| Alignment | the start on 256 bytes, rows in whole 64s. A row of iOS's is 4352 bytes | from the Pixel 10 Pro's port (scion-blazer, MIT), not from a data sheet |
| When a new address counts | at the start of the next frame: layer registers sit behind a switch | Google's driver; the Pixel 11's port does the same |

### The SMMU in front of it

The controller reads memory through an SMMUv3 of its own (`0x0ED80000`, stock device tree). What matters is whether the boot loader leaves it on:

- **off, and letting accesses through**: a layer's address is a place in memory. A surface can be shown if it is in one piece. This is what is written;
- **on, or refusing**: the address would need page tables. **Not written, on purpose.** The boot loader's own picture is on the glass through whatever
  is set up; taking the SMMU over means replacing its stream table under a layer that is being read, on a block whose state nobody has seen. In that
  case the driver says so and frames are copied as today, but into the boot loader's buffer alone.

What points to "off": a public mainline Linux for the Pixel 10 Pro Fold drives this controller with no SMMU in its device tree, on contiguous memory;
and the Pixel 10 Pro's port found two other SMMUs of this chip off. Android's hypervisor owns the SMMUs on a stock phone, but it is started by Android's
kernel, not before it: that it is not there under this kernel is a conclusion, not a measurement. **So direct scan-out can't be promised**, and the copy
stays as the way back.

The driver only ever reads three of its registers (`CR0`, `CR0ACK`, `GBPA`) and prints them at start.

## What was written

| File | What |
|---|---|
| `drivers/display/core/hakios.disp_flip.h` | who holds which surface: waiting, shown, held, given back. No hardware, tested on a computer |
| `drivers/display/core/hakios.disp_idle.h` | when the panel may rest at a lower rate |
| `drivers/display/core/hakios.disp_core.c` | `hakios_disp_scan()` and what goes with it; does what the two above say |
| `drivers/display/dpu/lga/hakios.dc9x00.h` | `dc9x00_scannable()`: can the controller read this surface as it is |
| `drivers/display/dpu/lga/hakios.lga_dpu.c` | the Pixel's answer to that, with the SMMU's state |
| `drivers/display/sweetfb/hakios.sweetfb_scan.h` | is a swap one surface that covers the display; and a copy that leaves out rows a buffer already holds |
| the fork's `SweetFramebufferScanout.h`, `SweetSurfaceScanout.h` | which frames qualify and the way back to the copy; four surfaces in one piece of memory, lent to backboardd |
| the fork's `SweetFramebufferDamage.h` | the copy without the rows that are there already (`sweetfb_damage=1`) |

The driver's half is tested on a computer (`tools/disp-flip-test.sh`, `tools/sweetfb-scan-test.sh`, `tools/dc9x00-test.sh`,
`tools/disp-pacing-test.sh`: sanitizers, and copies with one mistake each, all of which have to fail).

The Galaxy S9's table has no such answer (`scannable` is not set), so nothing changes there. Its own way (`fb_zc=`) is separate.

### A surface's way

1. `swap()` gets a frame of one surface that covers the display, is in one piece and is drawn at the panel's size. Its cache lines are written to memory
   and it is handed to the core. Any other frame is copied.
2. At each refresh the core asks whether the GPU is through with it. If so, its address goes into the layer and the frame is started **at that refresh**:
   one refresh sooner than a copied one.
3. The surface before is held until the controller reports that the new frame began (looked for 1 ms after the start). By then the frame before is over,
   since only one is sent at a time. A frame's end half a refresh later is taken as proof too.
4. Only then does `swap()` return, so CoreAnimation does not draw into a surface that is still read. With two surfaces the whole next frame, CPU and GPU,
   has to fit into what is left of the refresh: about 7 ms at 120 Hz.

The surface that is shown is kept even though the panel has its own picture: a panel that wakes up is sent it again.

### When something is wrong

| What | Then |
|---|---|
| the controller cannot read the surface (address, rows, SMMU, colours) | that frame is copied; the first reason is logged |
| a frame's beginning or end is never reported (4 refreshes) | surfaces are copied from now on; the frame that waited is copied; what is held is given back after 64 refreshes |
| the GPU never finishes | shown as it is after 120 refreshes |
| a frame of several layers or a part of the display, the screen turned off | the surface on the glass is first copied into the panel's own buffer, then as before |
| no memory in one piece | an ordinary surface, which is copied |

Nothing new to show means nothing is sent: the panel keeps its picture.

### A lower rate at rest

Of the two rates the panel's driver can set, 60 and 120 Hz, the lower can be used while no picture changes (`disp_idle_hz=60`). Before the next frame
the panel is told 120 Hz again. After each change the core looks for the pulse again for a few refreshes, on a timer; frames shown in that time may tear.
That is why it is off by default, and separate.

## Boot arguments

| Boot argument | What |
|---|---|
| `disp_scanout=0` | default: every frame is copied |
| `disp_scanout=1` | dry run: surfaces are made in one piece, looked at, the first answer is logged, and everything is copied |
| `disp_scanout=2` | shown as they are where possible |
| `sweetfb_damage=1` | for copied frames: rows that a buffer already holds are not written again, and a frame that is the same as the one shown is not sent |
| `sweetfb_prof=1` | how long the copy of a frame takes on this phone, every 600 frames; `disp_scanout=` and `sweetfb_damage=1` print it too |
| `disp_idle_hz=60` | the panel at 60 Hz while nothing moves; `disp_idle_ms=N` after so long (1000) |

First look: `disp_scanout=1`, and read the lines `lga_dpu: its SMMU:` and `disp: lga-dc9x00: the first surface offered`. If that says "could be shown as it
is", `disp_scanout=2`.

## What the copy costs

**Not measured on this phone.** The line `SWEET FB: … frames copied, each in … us` says it there.

The nearest there is, on a Pixel 10 Pro, by its port's author: 1.5 to 2.1 ms for a frame of 11.3 MB, from cached memory into
write-combined memory as here, and about 5 ms before he made the copy faster (Scion-Project/scion-blazer,
`research/ios26-phaseb-r1/display/`: FB120.md, PLAN.md). His conclusion: with a copy of 2 ms, 120 Hz fits, as 2.9 ms are left between
the end of a transfer and the next pulse. So the copy alone need not be what keeps a home screen from 120.

A frame of this phone's size on an Apple M1 (a Mac mini that was busy with
other builds; 400 frames, two sources and two buffers in turn, ordinary cached memory; the middle value, in ms):

| | fast cores | slow cores (`taskpolicy -b`) |
|---|---|---|
| copied row by row, as the kernel does | 0.36 to 0.42 | 0.91 to 0.97 |
| each row hashed, none copied (`sweetfb_damage=1`, nothing changed) | 0.78 to 0.94 | 1.71 to 1.77 |
| each row hashed and copied (everything changed) | 0.95 to 0.97 | 2.58 to 2.60 |

What this says: hashing is **dearer than copying** for the processor, on that computer. It is worth trying only for the memory writes
and the frames it saves; a vector version came to about the copy's own time, so it was left as it is. What it does not say: the phone's
time. There the GPU has just drawn the surface, so its lines are not in the processor's caches, and the memory and cores are others.

Writing a surface's cache lines back (`dc cvac`, what scan-out costs instead) took 0.06 ms on the M1 whether anything was in the
caches or not: about a cycle a line, so that core probably does nothing for it. **That number is of no use for the phone.**

## What was run

Whole `FRANKEL` and `STARLTE` kernels were built with the fork's half. The `FRANKEL` one was started twice in QEMU with the Pixel's root over UFS and
ordinary memory where the controller would be: without these arguments, and with `disp_scanout=2 disp_idle_hz=60 sweetfb_damage=1`. Both
reached backboardd and ran on for minutes without a panic; in the second the four surfaces were made in one piece and the core took the display service on.
**No surface was offered in either**: iOS made no swap in that root (backboardd looked for a GPU that QEMU has not). So the way of a real surface, its giving
back and the way back to the copy are tested in the host's model only, and the fork's half of them is compiled and not run.

## What only a phone can say

- the SMMU's state: the line `lga_dpu: its SMMU: read: cr0 … gbpa …`;
- whether the controller reports a frame's beginning (`BE_INTR_STATUS` bit 0) with its interrupts left as they are: if not, each surface is given back a
  refresh late;
- whether two surfaces are enough for 120 a second with this GPU, and how long the write-back of the caches takes: the lines `disp: … surfaces shown as
  they are` and `SWEET FB: scan-out: … written back from the caches in … us` every few seconds;
- whether iOS 27's CoreAnimation really waits in `SwapEnd` and nowhere else. It decides by itself which surface comes next;
- tearing: whether the pulse's rising edge is the start of the blanking.
