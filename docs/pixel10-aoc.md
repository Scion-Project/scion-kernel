# The Pixel 10's always-on core: loading it, starting it, talking to it

The Pixel 10 (`frankel`, Tensor G5) has a processor beside the main CPUs that is on when they are not: the AoC ("always-on
compute"). The phone's sound goes through it ([pixel10-audio.md](pixel10-audio.md)), so do its motion and light sensors, and
with the screen off so does its touch screen. It runs only firmware signed by Google.

This kernel can now take the phone's **own, unmodified** firmware from the phone's **own vendor partition** at run time, have it
checked by the phone's security processor exactly as Android does, start it, and pass messages between its services and the
kernel's drivers. **None of it has been run on a Pixel 10.** It is checked on a computer against a made-up AoC. On a Pixel 10 Pro
another port got as far as the start, and the firmware then said nothing; [what is different here](#what-the-10-pro-did) may or may not be why.

Three rules hold everywhere below:

- Nothing of the firmware is in this repository: no bytes, no tables, no text of it.
- An image the security processor refuses is not started, and there is no way round that in the code. The registers that would start
  the AoC without the check are not written.
- Without `lga_aoc=` on the command line nothing happens at all.

## What is written

| File | What |
|---|---|
| [`drivers/soc/lga/aoc/hakios.lga_aoc.h`](../drivers/soc/lga/aoc/hakios.lga_aoc.h) | **for other drivers**: open a service by its name, send, receive, be told when something arrived and when the service comes and goes |
| `hakios.lga_aoc.c` | the steps, the order of the start, crashes, the restart |
| `hakios.lga_aoc_hw.c` | its memory, the file out of the vendor partition, the supplies, the two trusted sides |
| `hakios.lga_aoc_bells.c` | the twenty mailbox pages, which are doorbells |
| `hakios.lga_aoc_ports.c` | the table of open services |
| `hakios.aoc_image.h`, `aoc_params.h`, `aoc_ipc.h`, `aoc_hwmgr.h`, `aoc_crash.h` | in plain C, no kernel in them: is the file an image that fits; what the firmware is told; queues and rings; the question to the trusted service; its own words after a crash |
| `drivers/soc/lga/gsa/hakios.gsa_aoc.h` | the request to the security processor: one command, for one place in memory; every other is refused before it is sent |
| `tools/lga-aoc-test.sh`, `lga_aoc_test.c`, `aoc_model.h` | the test, see [below](#how-it-is-checked) |

## The steps

`lga_cpm=3` is needed for all of them, `trusty=2` from step 2 on. **Each step from 2 on is for the phone's owner to approve first.**

| | What it does | Writes | A good answer in the log |
|---|---|---|---|
| `lga_aoc=1` | looks: has it power, are the sensors' supplies on, its power registers and doorbells | nothing | `the power processor calls its part of the chip 2` (or 3), and a line for the supplies |
| `lga_aoc=2` | asks the trusted service what state it is in | nothing to the AoC. Trusty keeps the message pages it is given until the next boot | `asked: state 0` |
| `lga_aoc=3` | reads the firmware out of the vendor partition and looks at it | nothing | `firmware 16495511-polygon, 24804032 bytes behind a header of 4096` |
| `lga_aoc=4` | puts it in place, has it checked, starts it, lists its services. No driver may use them | the AoC's memory, its reset, its doorbells | `the security processor found the firmware good`, `started: state 2`, `THE ALWAYS-ON CORE RUNS`, a line for each service |
| `lga_aoc=5` | the same, and the drivers that ask for a service get it | the same | what those drivers say |
| `lga_aoc_power=1` | with it, step 4 may switch on the sensors' two supplies if they are off | two rails of the main power chip | `the sensors' supplies: 1.8 V on, 3.3 V on` at the next look |
| `lga_aoc_restart=N` | after a crash it is started again, at most N times | as step 4 | |

If step 1 says that both supplies are on, `lga_aoc_power=1` is not needed. If they are off, step 4 stops and says so. The supplies are LDO7S (1.8 V)
and then LDO5S (3.3 V), as Android switches them, at the voltage that is already set in them: only the switch is written, and a
rail set to anything else than its stock voltage is not switched on (`hakios_lga_cpm_sensor_rails_on`).

Not together with the sensors' own driver when it reads them over the pads (`lga_sensors=`): see the next section.

**What to look at when step 4 fails**

| The log | Means |
|---|---|
| `its part of the chip has no power` | subsystem 0 is off. Nothing was touched; Android never switches it either |
| `the AoC's memory is in use as this kernel's own` | the boot loader's stage before this kernel did not keep `0x8d200000` + 48 MiB out of the memory it hands over. That has to be put right there; nothing was written |
| `before: state 1` or `2` | somebody loaded it already. It is not written over |
| a line of the security processor's with an error | it does not take the file as it was put there. Nothing runs |
| `it was told to start and never said anything` | what happened on the 10 Pro. The lines before it show the first words of the shared memory: `a0cda7a` there means that it never got as far as reading its parameters over |
| `THE ALWAYS-ON CORE IS GONE`, `its own words:` | it crashed; the sentence is the firmware's own |

## Whose pads

Once the firmware runs, it drives the pads of the sensors, and with the screen off the touch screen's bus. The two sides do not
notice each other: both would drive the same wires.

| Pads (of the AoC's pin controller) | Whose while it does not run | Whose while it runs |
|---|---|---|
| 0 to 7, 47 to 50: microphones, the amplifiers' samples | nobody's: no other block can drive them | the AoC's |
| 33 to 36, 67, 68: the sensors' two buses | a driver of this kernel's may use them | the AoC's; that driver has to stay off |
| 71 to 74: the touch screen's bus | the main CPU's | shared: the main CPU's while the screen is on, and asked for |
| 41, 42: the amplifiers' selects | the main CPU's | the main CPU's, through the second page of registers the two share |

`hakios_lga_aoc_about()` says whether it runs, or was told to start and has not been taken down for certain; a driver that uses one of
these pads itself asks it first. **Do not give `lga_aoc=4` or `5` together with an argument that has the sensors read over the pads.**

The touch screen's bus is handed over by messages on a service of the firmware's, `com.google.tbn_service`. Until that is written the touch driver
([pixel10-touch.md](pixel10-touch.md)) does what it did: it looks whose the bus is, by the function its data pad is on, and stops when it is not the main
CPU's. So with `lga_aoc=4` touch may stop; that costs the touch screen until the next boot, nothing else.

## How it starts

The order is that of Google's driver, read for the facts.

1. Power: subsystem 0 has to be on (asked, never switched), the sensors' supplies too.
2. The file `/vendor/firmware/aoc.bin` of the running slot is read. It is a header of 4096 bytes with the signature, then the body. What
   the header and the body say of themselves has to fit: the kind, the place `0x8d200000`, the length, the version as text.
3. The trusted service has to say "empty" (0). An AoC that already runs is left alone.
4. The body goes to `0x8d200000`, the header right below the shared memory, everything else in the 48 MiB is zeroed, and the kernel's
   mapping of the image's part is taken away again: once it is checked, it is closed to the main CPU.
5. A zero to the AoC's reset at `0x0b4c0480`. Its doorbells are listened to.
6. Command 90 to the security processor with the two places and the body's length. It checks Google's signature. Any answer but "good" ends it here.
7. A block of 28 values in the shared memory tells the firmware where it is: the board (`0x70303`, FL5), the chip (B0), its heaps, a random seed.
8. The trusted service `com.android.trusty.gsa.hwmgr.aoc` is told to start it.
9. Within 10 s the firmware writes `0xa0c00a0c` at the start of the shared memory, and its table of services behind it.

It is stopped the way it was started, by the trusted service: shut down, then unloaded. Its power domain is never switched, because the USB port
hangs on the same one. Google's driver does switch it before a restart, so whether `lga_aoc_restart=` works at all is an open question.

**The SMMU.** The AoC reaches the phone's memory through `amb_smmu` (`0x05b80000`, streams `0x8300` and `0x8309`), the same one the security
processor uses. This driver writes nothing there, for one reason: Android's does not either. With the security processor in charge, Google's driver
makes no mapping for those streams (`aoc_configure_iommu` is the other branch), although its kernel is built so that a device without mappings
reaches nothing (`CONFIG_IOMMU_DEFAULT_DMA_STRICT`). The AoC works there all the same, so its way to `0x98000000` does not seem to depend on what
the kernel writes. That is a conclusion from reading, not a measurement. The Pixel 10 Pro Fold's Linux (see Sources), whose AoC did run, maps the
windows of the firmware's own table and `0x98000000` to the reserved memory. If this phone's AoC stays silent, that is the first thing to try next.
The driver reads the SMMU before the check, as it does for the flash's keys, and stops if it translates or refuses (`the SMMU in front of it
translates`). With the SMMU passing everything, which is how a Pixel 10 Pro's was found, nothing but Google's signature on it holds the firmware to
its own memory.

## How it is talked to

A service has a name, and one or two directions. Each is a **queue** of fixed slots, one message each, or a **ring** of bytes. The counters
that say how full it is are in the shared memory, one side writes each. A message rings a doorbell; bytes in a ring do so only if the
service's flags say so. What the firmware writes there is not trusted: every place and size is checked against the shared memory before it is used,
every counter is checked before it is believed, and a service that makes no sense is left out and named in the log.

A driver's side is `hakios.lga_aoc.h`. A port can be opened long before the AoC runs, and stays good through a crash:

```c
static const struct lga_aoc_client client = {
	.service = "audio_output_control",
	.online = came_or_went,         /* it is there; or it is gone, and what was sent is lost */
	.arrived = something_came,
};
why = hakios_lga_aoc_open(&client, &port);
...
why = hakios_lga_aoc_send(port, message, sizeof(message), 100);
why = hakios_lga_aoc_receive(port, answer, sizeof(answer), &n, 500);
```

**A crash** is noticed by the last doorbell, by the first word of the shared memory gone, or by a client that gets no answers and says so. Every port goes
offline, the firmware's own sentence about it goes to the log, and it is shut down.

## What the 10 Pro did

The port to the Pixel 10 Pro (see Sources) tried this too. The security processor took the stock file in 50 ms, the
start was answered with "running", and for 12 seconds the first word of the shared memory stayed the parameters' own. Its notes have no cause. These
are the differences between that try and Android; the ones that can be, are gone here:

| Difference | Here |
|---|---|
| The chip's revision and product were 0 | as Android: 1.0 and 5, from the device tree's `soc_compatible` |
| "Memory interface let go during a call" was 0 | 1, which Android's daemon always sets before the start |
| The nominal-voltage value was 0 | 1, as Google's driver works it out from a tree that does not have the property |
| Two heaps for sound had addresses | 0, with their sizes: this phone's tree has no `mmap-use-kernel-heap` |
| No write to the reset at `0x0b4c0480` was found in its notes | written, as Google's driver does |
| Trusty's interrupt (INTID 13) was not served, so its calls took their whole time limit: the start 3 s instead of 12 ms | **the same here**: this kernel's Trusty link is polled too |

A mainline Linux on a Pixel 10 Pro Fold has since run its AoC, by its authors' account, with sound through both speakers. It has the same chip and
asks for the same things in the same order. It gave the two sound heaps addresses, left "let go during a call" at 0 and wrote `0x0b4c0480` only after
a power cycle, so none of those three is likely to be the 10 Pro's cause. What the Fold had and the 10 Pro had not: the chip's numbers, the
nominal-voltage value 1, Trusty's interrupt, and the SMMU's windows. The first two are here. If this phone's AoC stays silent, the SMMU's windows and
then Trusty's interrupt are what is left.

## How it is checked

`tools/lga-aoc-test.sh` runs the driver as it is, all of its files, on a computer with real threads, against a made-up phone: a power
processor, a trusted service, a security processor that checks what it is given, a vendor partition with a made-up image, and a
firmware that writes its tables, answers, says nothing, answers nonsense, rings without end, or crashes. 27 scenarios, under the address,
undefined-behaviour and thread sanitizers. Then 78 mistakes are put into the driver one at a time, and each has to be noticed. The request to
the security processor has its own test (`tools/lga-gsa-test.sh`).

That shows the order, the locking, the bounds, and what happens when something fails. It cannot show that the real firmware does what
the made-up one does.

## Only the phone can say

- Whether the memory at `0x8d200000` is kept out of what this kernel is given. Step 4 checks before it writes.
- Whether the sensors' supplies are on at the start. Step 1 says.
- Whether the firmware speaks. Step 4 says.
- Which services this version has, by which doorbells. Step 4 lists them.
- Whether it can be started a second time without its power domain having been off.
- Whether touch keeps the bus when it starts with the screen on.

## Sources

| What | From |
|---|---|
| The order of the start, the parameters, the queues and rings, the mailboxes, the crash dump | Google's kernel modules, `aoc` (GPL-2.0) and `aoc_ipc` (GPL-2.0 or Apache-2.0), `gsa` (GPL-2.0), as GrapheneOS mirrors them (`kernel_pixel`, branch `17-qpr2-muzel`). Read for facts; no code of theirs is here |
| Addresses, interrupts, the board's numbers, the supplies | the phone's stock device tree and its overlays, from Google's factory image (read, not redistributed) |
| The lengths, load address and version of the phone's own `aoc.bin`; that Android's daemon sets one of the parameters; the sensors' and the touch bus's service names | read from the phone's own `aoc.bin` (its headers), `bin/aocd` and libraries **by a separate reader**, who described them in words. Whoever wrote the driver has not opened those files |
| What the Pixel 10 Pro Fold's Linux does | `omamobile/linux-omamobile` pull requests 417, 423, 433 and 461 (`drivers/soc/google/lga-aoc.c`, `gsa.c`, GPL-2.0). Read for facts; no code of theirs is here |
| What the Pixel 10 Pro did; the names and numbers of the trusted service's messages | the public notes of its port, `TheAndersMadsen/ios-on-pixel-10` at `803ec976174e` (MIT, Anders Madsen): `devices/blazer/evidence/a7-aoc6-r3.txt`, `a7-aoc13-tlog-r1.txt`, `NOTES.md` item 5, `research/ios26-hw-investigation-r1/AOC.md` |
