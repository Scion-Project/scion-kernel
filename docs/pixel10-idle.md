# The Pixel 10's idle cores: switching them off

An idle core of the Pixel 10 (`frankel`, Tensor G5) waits in WFI under this kernel: its clock stops, and it stays powered. The phone's
firmware can switch a core off and on again, through PSCI, and the stock device tree says how long that takes. The Galaxy S9 has had
the code for this for a while (`sweetc2=`, [ios27/CPU-IDLE.md](ios27/CPU-IDLE.md)), so the Pixel uses the same: the rules are now in one place for both phones, with a small table
each. **None of it has run on a Pixel 10, or on an S9. It is off unless a boot argument asks for it.**

Two changes outside this repository are needed before a Pixel can use it, one of them in the boot shim: see "What else it needs". The kernel
looks for both, and **refuses by itself** when one is missing.

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| How a core is switched off | PSCI `CPU_SUSPEND` (`0xC4000001`), `enable-method = "psci"`, by SMC | the stock device tree (`/psci`, `/cpus`) | certain |
| The number for "this core alone" | `0x40000003`, in PSCI 1.0's extended format: bit 30, a power-down | the stock tree (`arm,psci-suspend-param` of the first idle state of each kind); the format: Arm DEN 0022 | certain as a number. That the firmware takes it from this kernel is for the phone to say |
| Little cores (0, 1) | 132 µs to switch off, 296 µs to come back, worth it from 3610 µs | the stock tree (`entry-latency-us`, `exit-latency-us`, `min-residency-us`) | certain |
| Middle cores (2 to 6) | 130, 274, 2720 µs | the same | certain |
| Big core (7) | 110, 413, 3950 µs | the same | certain |
| The core's timer | stops with it (`local-timer-stop`) | the same | certain |
| Deeper states | `0x40010033` and `0x40020333`, a whole cluster, from 10 ms on | the same | certain; not used |
| At which level a core comes back | EL2, the level the firmware was called from | Arm DEN 0022 | strong |

Read from Google's factory image CP4A.261205.008.B3. No closed file and no kernel source was read for this page.

## What is written

| File | What |
|---|---|
| [`drivers/power/idle/hakios.idle_down.h`](../drivers/power/idle/hakios.idle_down.h) | the rules both phones share: which cores may, when it is worth it, when a core has to be woken, and whether the firmware reads the number as it is meant |
| `drivers/power/idle/lga/hakios.idle_lga.h` | the Pixel's numbers, the table above |
| `drivers/power/idle/exynos/hakios.idle_exynos9810.h` | the S9's, unchanged |
| `drivers/power/idle/lga/hakios.lga_idle_guard.h`, `.c` | the refusal: `sweetc2=` without the fork's rules or the shim's way back switches nothing off |
| `tools/idle_down_test.c`, `tools/idle-down-test.sh` | the test |

The kernel's half is `osfmk/arm64/sweet_c2.c` in the XNU fork. The headers are copied beside it (`profiles/ios-27.copy`).

## The rule

A core goes off only if all of this holds:

- it is one that may: `sweetc2=1` the little ones, `sweetc2=2` all. **Never the core the kernel started on**, whichever that is
  (`bootcpu=`): it keeps the others' timers;
- its next timer is at least the kind's shortest useful time away, and its last idle lasted that long too;
- no driver has asked for cores that answer at once, and the firmware did not refuse a moment ago;
- it was not switched off **100 times** already. That is the Pixel's limit until somebody has watched it (`sweetc2max=0`: none).

Before it goes, it asks the first core to wake it for its next timer, one way back and 100 µs early. Any interrupt sent to it wakes it
as well.

The self-check refuses, and says why, if the firmware is older than PSCI 1.0 or does not use the extended format: `0x40000003` means
something else in the other one. A watchdog on another core looks at every core that is off; one that is overdue is sent
an interrupt, and if it still does not come the whole thing is switched off for good and the log says which core it was.

**The Pixel's kernel refuses on its own.** If `sweetc2=` is on the command line, it looks at start-up, long before the first core could go,
whether it was built with the fork's rules (`SWEET_C2_IDLE_DOWN` in the fork's `sweet_c2.h`), and asks the boot shim whether it brings a core
back: HVC `0xC6005346`, answered `0x53460001`. An older shim answers -1. If either is missing, no core is switched off for as long as the kernel
runs, and the log has one of

    lga_idle: sweetc2=2 REFUSED, no core is switched off: <what is missing>
    lga_idle: sweetc2=2: the fork's rules and the shim's way back are there

The number is ours, one like the shim's other call (`0xC6005343`), and never reaches the firmware. `sweetc2dry=1` measures either way.

The cores that rest because the phone is hot (`lga_thermal=`) get no work, so they idle, and are the first to be switched off. The
two do not know of each other and need not. Speeds (`lga_cpufreq=`) are set per cluster, and nothing here touches them.

## Boot arguments

| Argument | What |
|---|---|
| `sweetc2dry=1` | **only measures**: for each core, how long its idles were and how often the rule would have switched it off. No call to the firmware |
| `sweetc2=1`, `sweetc2flags=8` | asks the firmware which format it uses, checks each core, prints, switches nothing off |
| `sweetc2=1` | the little cores |
| `sweetc2=2` | every core but the first |
| `sweetc2cpu=N` | only the kernel's core N |
| `sweetc2max=N` | at most N times per core. Left out: 100 on the Pixel, no limit on the S9. 0: no limit |
| `sweetc2delay=S`, `sweetc2log=S` | starts after S seconds (60), a report every S seconds (30) |

First on a phone: `sweetc2dry=1`. Then, with the two changes below in: `sweetc2=1 sweetc2flags=8`; `sweetc2=1 sweetc2cpu=1 sweetc2max=1`,
one core, once; the same with 10; a middle core; the big one; then `sweetc2=2`.

## What else it needs

1. **The XNU fork**, `osfmk/arm64/sweet_c2.c` ([xnu#210](https://github.com/Scion-Project/xnu/pull/210)): the tables and the rules from these headers in the place
   of its own copy. Without it the Pixel's kernel measures with the S9's times. It needs these headers, so it lands after this, and
   `fork_commit` in `profiles/ios-27.conf` moves to it.
2. **The boot shim** ([scion-soc-lga#14](https://github.com/Scion-Project/scion-soc-lga/pull/14), `shim/start.S`): it holds EL2 and gives a core that `CPU_ON` starts an entry
   of its own, which sets that core's EL2 up. A core that comes back from `CPU_SUSPEND` arrives at EL2 in the same way and needs the
   same. Without it, the first core that is switched off comes back with the shim's EL2 gone: pointer authentication traps, and its
   next call to the firmware goes nowhere. That is what the refusal is for.

## Tested

- On a computer, `tools/idle-down-test.sh`: 14300 checks of the rule with both phones' tables, by itself and on a made-up phone, and of the refusal, and
  46 planted mistakes, all caught.
- In QEMU, eight cores, `sweetc2=2`. QEMU's own `CPU_SUSPEND` is only a WFI, so a **model of the firmware** in a test copy of the shim stood
  in for it: the core's timer off, a wait at EL2, its EL1 and interrupt registers lost, then back at the address it gave. The model is
  written by the same hand as the code: it shows that the way back works, not that the Tensor's firmware takes it.

  | Kernel | Shim | What happened |
  |---|---|---|
  | with the fork's change | with the change, on the model | allowed. In 100 s all seven cores that may were switched off 350 times and came back 345 times, the other five being off at the last report. Cores 1 and 2 stopped at their 100. None stuck |
  | with it | the same model, but no answer to the question | **refused**. The self-check itself passed and nothing else stood in the way: 0 power-downs in 70 s, every try counted as held (`blk`) |
  | with it | the shim as it was | refused; the self-check says no too, QEMU's PSCI has the original format |
  | the fork as it was | with the change, on the model | refused, for the fork's part; the self-check says no too, to the S9's number |

- The FRANKEL gate (`qemu/frankel-ios27-gate.sh`) passed with the change in and off. The STARLTE kernel builds with it; it was not started.

**Not tested: any phone.** The S9 has to be run again with `sweetc2=2` before the fork's change goes into a build for it.

## Only the phone can say

- Whether its firmware takes the number from this kernel, and brings a core back at all.
- Whether an interrupt between cores wakes one that is off without anything else being set. Android sets nothing else in its
  idle path that the device tree would show, and the firmware has its own.
- Which of the interrupt controller's registers survive. The kernel sets them again either way and counts what was lost (`gic-lost`).
- What it saves. The dry run says how often; only the gauge says how much.

## What comes after

Whole clusters, `0x40010033` and `0x40020333`: the last core of a cluster asks for more, and the firmware does it if every other
one of that cluster is off. They want 10 ms of quiet and up to 1.7 ms for the way there and back, and the shared cache goes with them. They belong after
the first stage has run for days.
