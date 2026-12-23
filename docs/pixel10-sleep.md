# The Pixel 10's sleep

With its screen off a phone should use a few milliwatts, and still ring. The Pixel 10 (`frankel`, Tensor G5) cannot sleep at all under
this kernel: the XNU fork says "FRANKEL PM: system sleep disabled" and iOS stays awake behind a dark screen. This page is the plan, in the
order in which the pieces can be tried, and says what is missing for each. The first piece is written: the rule for when a sleep
may begin and what ends it, and a rehearsal of it that stays awake (`lga_suspend=1`). **There is no step that sleeps yet, and nothing here
has run on a phone.**

## The two kinds of sleep

| | What happens | What it needs | What it saves |
|---|---|---|---|
| **Suspend to idle** (first) | iOS and the drivers are quiet, seven cores wait, the core the kernel started on looks at five lines 20 times a second | the fork's hooks below, and drivers that can stop | iOS's own work, the seven cores' clocks. The chip stays on |
| **The chip's own sleep** (later) | the same, then every core is switched off and the CPM, the chip's power controller, stops memory and fabric | every block below switched off, wake-up by interrupts, the boot shim's `CPU_SUSPEND` | most of the rest |

Stock Android has both in its kernel. Which of them its firmware makes it take is not in any file; `/sys/power/mem_sleep` on a stock phone says it.

## What wakes the phone

| What | Where | Level | From | How sure |
|---|---|---|---|---|
| Power key | CPM pad `0x30` | low while held | the stock tree, `gpio-keys`, `wakeup-source` | certain |
| Volume down, up | CPM pads `0x33`, `0x34` | low while held | the same | certain |
| The modem (a call, a message, data) | CPM pad `0x19`, `CP2AP_WAKEUP` | high while it wants the kernel | the tree; the level: Google's modem driver | certain; strong |
| Wi-Fi | CPM pad `0x20`, `WLAN2AP_HOST_WAKE` | high | the tree: the pad is pulled down | the pad certain, the level likely |
| The clock | the alarm in the main PMIC, CPM service `0x0A`, told by the CPM's virtual interrupt 0 | | the tree, Google's clock driver | strong |
| Sensors, sound | the always-on core, virtual interrupts 7 and up | | the tree | strong; not needed first |

All five pads belong to the CPM's pin controller, `0x05280000`, which always has power and which the tree calls able to wake the chip
(`sswrp-wakeup-capable`). The PMIC's own interrupts come in there too (pads `0x0a`, `0x13`).

## What is written

| File | What |
|---|---|
| [`drivers/power/suspend/hakios.s2idle.h`](../drivers/power/suspend/hakios.s2idle.h) | the rule, for any phone: may a sleep begin, which line ended it, how long is the next wait |
| `drivers/power/suspend/lga/hakios.lga_wake.h` | the Pixel's five lines, and whether their controller answers |
| `drivers/power/suspend/lga/hakios.lga_suspend.c` | `lga_suspend=1`, the rehearsal |
| `tools/s2idle_test.c`, `tools/s2idle-test.sh` | the test |

The rule:

- **No sleep begins while the modem's line is high.** It wants something, and Android's driver refuses as well.
- A line at its waking level when the sleep begins wakes nothing until it has let go once. A key held down, or a pad nobody
  drives, would otherwise end every sleep at once.
- A waking level counts when a second look, 5 ms later, agrees. The looks are 50 ms apart, so a press of a tenth of a second is always seen.
- While the pads do not answer (all ones, all zeros) nothing wakes but the clock.
- Every sleep has an end by the clock.

The Galaxy S9 sleeps by a loop of its own (`drivers/power/exynos/suspend`), over an interrupt controller's pending bits
and not over levels. It works, and is left as it is.

### The rehearsal

`lga_gpio=1 lga_cpm=3 lga_suspend=1`. A minute after the start it asks the CPM which parts of the chip have power, nine questions. Then
ten times it does what the sleeping core would do for at most a minute: read the five pads, and say what would have woken the phone. No
register is written, and iOS notices nothing. Without `lga_cpm=3` it says so and still rehearses.

| Do | Expect in the log | Otherwise |
|---|---|---|
| nothing, no SIM, Wi-Fi off | `woken by the clock after 60000 ms` | `woken by Wi-Fi` or `the modem`: that pad's level is not as assumed, or its chip is off and the pad floats |
| press power once | `woken by the power key after … ms` | `the clock`: a short press falls between two looks |
| hold volume down as one begins | it runs on; the next press wakes | |
| with the modem running (its own driver) | nothing, or `would not have slept: the modem` for a moment | for ever: the driver has to answer the line first |
| read the nine power states | the GPU, the codec and the slow buses off when nobody uses them | each one that is on is in the list below |

## What is missing, in order

### 1. Suspend to idle: the XNU fork

The fork has all of it for the S9, under `#if defined(STARLTE)`. For `FRANKEL` the same places need a back end, `osfmk/arm64/lga_s2idle.c`,
over the header above:

| Where in the fork | What the Pixel needs there |
|---|---|
| `iokit/Kernel/IOPMrootDomain.cpp`, "FRANKEL PM: system sleep disabled" | the same switch as the S9's: on only with a boot argument |
| `iokit/Kernel/arm/SweetCPU.cpp`, `initCPU(false)` | a core that comes back: accepted, not a panic |
| the same, `startCPU` | a parked core is woken by its flag and an event, not started again |
| the same, `quiesceCPU` | the seven others wait in WFE for that flag, their timers masked; the first core waits as below |
| the same, `haltCPU` | the core marked as stopped |
| `iokit/Kernel/IOCPU.cpp`, four calls | before the sleep, console off, console on, after it. The last tells iOS which line it was, and the keys' driver of a key pressed |
| `pexpert/arm/pe_fiq.c` | the interrupt controller's shared interrupts masked for the wait and put back. The first core's virtual timer alone ends each WFI |

The first core's wait: `s2idle_begin()`; then WFI on its virtual timer for `s2idle_wait_ms()`, read the pads, `s2idle_look()`, until it is not
`S2IDLE_SLEEPS`. The pads are mapped before the sleep: no lock, no thread and no log line inside the wait. A watchdog that runs (`wdt=`) is
fed there too, as on the S9. Of these pads only the levels are read, so nothing in the pin controller changes. The first sleeps need
a short end by the clock, 10 s, until a key has been seen to wake it.

### 2. The drivers

| What | What it has to do before a sleep, and after |
|---|---|
| Modem | stop its timers, set `AP2CP_ACTIVE` low, and high again after; keep PCIe port 0 up, which stock allows (`google,allow-suspend-in-linkup`). `CP2AP_WAKEUP` high ends the sleep |
| Wi-Fi | tell the chip that the host sleeps, then take PCIe port 1 down. Stock refuses a sleep while that link is up |
| Storage | link and device into hibernation, the block's idle flag set. Its own start again after |
| Display, GPU, touch | off with the screen; that is before the sleep and not part of it |
| Always-on core | **stays on, always**: it holds sensors and, in a call, the sound between the modem and the speaker |
| USB | with a cable in there is no sleep at first; the S9 does the same |
| Keys | after the sleep, a press that woke the phone may be over: the sleep hands it to `lga_keys` |
| Thermal, speeds | the CPM guards the temperature by itself while the kernel's readings pause. The speeds go to the lowest before and are asked for again after |

### 3. The clock

An alarm more than a few minutes away should not keep a timer running. The alarm in the PMIC is set through CPM service `0x0A` (time in
seconds since 2020, one alarm). That is a write to the PMIC's clock, so it is a step of its own with an argument of its own. Until then the
first core's own timer ends the sleep, which is exact and costs its 20 looks a second.

### 4. The chip's own sleep

- The pads' interrupts instead of the looks: type and mask in the pin controller, wake-up through the CPM.
- Every core off through PSCI, with the boot shim's change (the page about idle cores, `pixel10-idle.md`, in its own pull request).
- Everything off that the CPM waits for: the codec, display, GPU, 2D engine, cameras, TPU, both PCIe parts, all three groups of slow buses, the DMA
  engines, USB. Its statistics (service `0x68`) name the one that is in the way: the first thing to read when it does not sleep.
- The idle flags (service `0x66` gives a small shared memory) for storage and DMA.
- The CPU's vote for the memory's speed taken back before, and put first after.

## Tested

- On a computer, `tools/s2idle-test.sh`: 3735 checks of whole sleeps with the Pixel's five lines, 35 planted mistakes, all caught.
- In QEMU: the FRANKEL gate passed with the driver in and off. With `lga_suspend=1` and neither `lga_gpio=` nor `lga_cpm=` it said that both
  are missing and stopped, and the run went on. QEMU has no such pads, so no rehearsal ran.

**Not tested: any phone.**

## Only the phone can say

- At which level each of the five lines rests under iOS, and whether the pads' inputs are on when Android has not run. That is what the rehearsal is for.
- Which parts of the chip the boot loader leaves on.
- How much suspend to idle saves: the gauge, over an hour with the screen off, before and after.
- Whether the firmware offers `SYSTEM_SUSPEND`.

## Sources

The phone's stock device tree and its overlay (Google's factory image CP4A.261205.008.B3), read for facts. Google's published GPL-2.0 kernel
modules for the Tensor G5 (modem, storage, power controller, CPM), read by an earlier reader who wrote down facts; none of their code is here. That
the host has to be woken before a sleep, that Wi-Fi's link must be down and that the memory's vote is taken back are facts that reader took
from the shipped `google-pcie.ko` and `google_irm_devfreq.ko`; whoever wrote this kernel's code has not opened them.
