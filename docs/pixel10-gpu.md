# The Pixel 10's GPU: from power to programs that draw

The Pixel 10 (`frankel`, Tensor G5) has an Imagination PowerVR DXT-48-1536, core 71.2.2448.1212. This page is about the **kernel's half** of its driver:
the core powered, its firmware started, memory, queues, compute, pictures, recovery, and the service a program draws through. What a program needs above
that (shaders, lists, Metal) is [`pvr-metal/`](../pvr-metal/README.md). No translation layer and none of Imagination's code is in either.

**All of it is written and tested on a computer. None of it has run on a Pixel 10.** The computer proves order, bounds, locks and what is written where;
it cannot prove that the core answers like the model.

## How it is laid out

| Folder | What |
|---|---|
| `drivers/soc/lga/gpu/` | the phone's: power, the firmware's hand-over to Trusty, start, the steps below, the lock and the thread (`hakios.lga_gpu_device.c`) |
| `drivers/gpu/pvr/` | what the firmware and the kernel share, and the commands between them |
| `drivers/gpu/pvr/mmu/` | page tables, addresses, and when memory taken back may be used again |
| `drivers/gpu/pvr/queue/`, `compute/` | rings of jobs, their order, what is over; compute jobs |
| `drivers/gpu/pvr/render/` | pictures: the places and pages for their triangles, lists of free pages that grow, both jobs of a picture |
| `drivers/gpu/pvr/program/`, `job/` | the few words of shader, state and lists the kernel needs for its own trials |
| `drivers/gpu/pvr/recovery/`, `interrupt/` | the firmware's messages, what follows from a hang, a fault or a dead firmware |
| `drivers/gpu/pvr/user/` | what programs may ask for, checked; the IOKit service `HakiosPVR` |

All but the glue to XNU (the `.c` files of the first folder and `hakios.pvr.cpp`) is plain C in headers that the tests of `tools/pvr-*-test.sh` and `tools/lga-gpu-*-test.sh` compile as it is.

## Steps

Off by default. Needs `lga_cpm=3` and, from step 3 on, `trusty=2`. Each step does what is before it too. Clock and power stay as the phone's own power
processor sets them; nothing here raises either.

| `lga_gpu=` | What happens | What the log says when it is right |
|---|---|---|
| 1 | the state of the GPU's subsystem asked, nothing switched | its state |
| 2 | powered, identified, its clock checked, off again | `71.2.2448.1212` and a timer that runs |
| 3 | its service in Trusty asked whether it is there | an answer |
| 4 | the phone's own firmware file (`/fw/rgx.fw.71.2.2448.1212` on the root) checked and handed over | accepted |
| 5, 6 | the firmware started; two commands it has to answer | both answered |
| 7 | page tables made, used, taken back | `page tables work as far as this side can see` |
| 8 | empty jobs through two queues | `four empty jobs went through two queues in order` |
| 9 | the firmware stopped and started, the jobs again | `the firmware was stopped and started again` |
| 10 | a shader that stores eight bytes | `the GPU ran a shader` |
| 11 | a triangle drawn into memory, every pixel looked at | `a triangle in memory: … 0 of neither` |
| 12 | 240 pictures of a moving one drawn into the display's boot picture | the same line for `a triangle on the display`, and the triangle on the glass |
| 13 | steps 7 and 8, then the GPU is given to programs | `programs may draw with the GPU` |

Step 11's line also says whether the picture was still in the GPU's cache when the job was over (`it was in the GPU's cache until that was written back`).
If so, pictures need the write-back that compute jobs already get; the kernel does not do it for pictures, because the vendor's driver does not.

## What a program can do

`IOServiceOpen` type 0 on `HakiosPVR`, one call a structure, both ways the same (`drivers/gpu/pvr/user/hakios.pvr_user.h`): memory in each of the GPU's
heaps, its own pages, a surface; free; write caches out; submit; wait; say that a job draws a surface, and ask whether others are done with one. One address
space a connection, and everything goes when it closes.

What is refused, and why:

- **Every size, address and count of a job is checked** against the memory of that connection. The fields that belong to the kernel (contexts, places for
  triangles, free pages, fences) are not in the structure at all.
- The words inside a program's own lists and shaders are **not** read. What they can reach is what is mapped in that connection's address space.
- The pages the core sorts triangles into are the kernel's, and must not be readable by shaders. They lie in a second set of page tables that only the
  firmware's sorting unit uses. A firmware that does not offer that (it says so when it starts) gets **no pictures from programs**, only compute.
- One piece of memory is at most 1 GiB; all new memory together at most a third of the phone's. 64 connections, 5 seconds a job, and a connection whose jobs hung
  sixteen times gets no more work. Page tables come from the firmware's 32 MiB: one connection gets at most as many as are left for the others.
- **Memory goes back only when nothing can reach it**: the jobs sent before it was given up, then the page tables, then the jobs sent until those were changed,
  then what the GPU's cache has of it. The command that empties the cache is as Google's published kernel module describes it; no phone has answered it yet.
- Not limited yet: a program's own pages and surfaces are only bound by 4 GiB a connection, and nothing counts them, or the kernel's pages for its lists, against
  the program that made them necessary.
- Only new memory can be mapped through the service. A program chooses the cache mode of what it maps, and the processor's attributes hold for a page and not
  for a mapping: a surface of another program must not change under it.

Any program that may open the service can map any surface by its number, as with the display's service. Surfaces between programs: the one that draws one it
has mapped says so behind its submit (`PVR_USER_WRITTEN`, eight at a time). The display does not show the surface before that job is over,
and another program can ask (`PVR_USER_DRAWN`). `drawing` in the status page is 0 while there is nothing to ask about.

## The first day: `pvr-ask`

Between step 13 and a compositor that draws with the GPU, one program ([`pvr-metal/ask/`](../pvr-metal/ask/)) puts 60 small questions to it through our own
driver: kernels, textures, triangles and pictures of our own. The same work is done by the simulated core the driver was written against, and where the two differ a
line says so, with what the chip said and which file is to blame. The order is from what everything needs to what can hang.

- **Build**, on a Mac: `TARGETS=ask SCION_ARCH=arm64e SCION_PAGE_SIZE=16384 tools/ios27/metal2/mk-pvr-metal.sh`; it is `$W/stage/pvr-ask`.
- **Bring it over**: `ENABLE_PVR_ASK=1 PVR_ASK_FILE=.../pvr-ask` for [`tools/ios27/pixel/build-root.sh`](../tools/ios27/pixel/build-root.sh) (step `78-pvr-ask`): launchd runs it once at each
  start. Boot with `lga_gpu=13`, after steps 1 to 12 were right one by one, and with software rendering as it is by default. With a root over the cable or in memory
  ([pixel10-root.md](pixel10-root.md)) Android's storage is only read.
- **Read it** in the log: every line begins with `pvr-ask: `. A question's line is there before it is put, so the last one is what the phone did not survive.
- **What it does to the phone**: jobs through the service `HakiosPVR`, and nothing else. It writes to no disk (but for `-p FOLDER`, by hand) and has no way to a
  clock or a rail; those are what the kernel's steps made them.

| Line behind a question | Meaning |
|---|---|
| `as it should be` | chip and model agree |
| `OTHER: … What it means: …` | the chip answers differently. The lines above have the numbers or the first pixel; the text names what in the driver rests on it |
| `ENDED: …` | a fault, a hang (30 seconds, the kernel's own limit for a job is 5) or a crash of that question's process. A small job is tried behind it, and if the GPU does that the next question is put |
| `THE GPU IS LOST` | three small jobs were not done either: the core did not come back. Start the phone again and go on behind it with `PVR_ASK_OPTIONS="-f N"`; the line has the N |

`pvr-ask -l` lists all questions with what follows from each. Two are wrong on purpose, a write to nowhere and a kernel without an end (`-r`): last, when the others are
right. Then the compositor: `ENABLE_PVR_METAL=1`.

**What stops the rest.** `store`, `where`, `exact` or `clear` wrong: nothing drawn can be right, stop there. `texels` or `levels` wrong: the pictures' layout in memory. `edges`, `weights`
or `solids` wrong: small differences in pictures, go on. `rows` wrong: small layers come out torn; `MM_LINEAR_ALIGN` of
`pvr-metal/driver/include/mm_driver.h` can be made 256, which costs a copy here and there. `bands`: only the soft edges of turned layers differ, go on. `samples`, `blended4` or `many4`
wrong: leave `MM_MSAA` off, as it is; all three right: put `MM_MSAA=1` into step `79-pvr-metal`.

## When it goes wrong

A job that hangs, faults or takes longer than five seconds is taken off by the firmware, which says whose it was. That connection's job is `FAILED`, whoever was
only in the way goes on. A firmware that falls silent is stopped and started, and the jobs that were on it fail. If it does not come back, every connection is told that
there is no GPU any more, and nobody waits for ever.

## What only the phone can answer

1. Whether the core answers like the model at all: steps 1 to 12, in that order.
2. Whether the caches of the CPU have to be written out. The stock device tree does not call the GPU coherent, the stock driver tells the GPU to look into
   the CPU's caches; this driver writes them out and takes nothing for granted.
3. Whether a finished picture is in memory or in the GPU's cache (step 11's line).
4. Whether the interrupt arrives. Without it the thread looks every millisecond while there is work.
5. All that `pvr-ask` asks (above): how the chip rounds, filters, clamps and orders things.
6. How long real work takes (its question `speed` is a first number). Nothing in this repository says yet whether the home screen reaches 120 pictures a second.

Not done: giving way in the middle of a picture (a long one of one program holds up the others), clock scaling of our own, counters, and the pages of the
kernel's tables are not counted against the program that caused them.

## Where the facts are from

The stock device tree and Google's published kernel module (dual MIT/GPL, used as MIT) for layouts and orders; Mesa's descriptions of older cores (MIT);
Anders Madsen's Pixel 10 Pro port (MIT); the FreePVR project's findings about this core (MIT, Apache-2.0); omamobile's Linux for this chip (GPL-2.0:
facts only), which drew 3D on it: the firmware's settings and the cleared table of the shared cache are what it runs with.
The values of lists and states were **measured**: the stock user-space driver was given shaders and pictures of this project's own on a computer, and what it
would have told the GPU was compared. [NOTICE](../NOTICE) says it file by file.
