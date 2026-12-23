# The Pixel 10's CPU speed

State: written, tested on a computer against a made-up phone, **not run on a phone**. Off by default (`lga_cpufreq=`).

Without this driver the four groups of cores run for ever at the speed the boot loader left them at, whatever that is. Too fast is the
danger: with all eight cores busy at full speed this chip has gone from 40 to 103 °C in about two seconds. So the ceiling came first,
and the speed second.

## How it is set

The Tensor G5's cores are in four groups, each with its own clock. For each there is one register, and what goes into it is not a
speed but a **level**: a place in the table that belongs to the chip, 0 the fastest. The chip's power-management processor, the
**CPM**, gives that table when asked; the hardware and its firmware then change the voltage and the clock together. This kernel sets no
voltage, has no call that could, and writes no level that is not in the chip's own table and marked usable there.

| Group | Cores | Lowest useful | Safe | Step 3: the stock tree's limit | Step 4: Android's limit |
|---|---|---|---|---|---|
| `cpu0`, little | 0, 1 | 422 | 1200 | 1632 | 2246 |
| `cpu1g0`, mid | 2 to 4 | 499 | 1200 | 1785 | 3052 |
| `cpu1g1`, mid | 5, 6 | 499 | 1200 | 1785 | 3052 |
| `cpu2`, big | 7 | 614 | 1200 | 2073 | 3782 |

In MHz. What is used is always the nearest step of the chip's table at or under the number. "Safe" is our choice, see
[The ceiling](#the-ceiling); the others are stock's.

## How sure each fact is

| Fact | From | How sure |
|---|---|---|
| The four groups, their names and which cores are in them | the stock device tree (`cpufreq-clk-domain`, `dvfs-helper-domain-name`) | certain |
| The registers: 0x200c0790 and every eight bytes after it; the shared cache's at 0x200c0780 | the stock tree, Google's GPL-2.0 module (`google_cpufreq.c`), omamobile's `google-lga-cpufreq.c` | strong: omamobile sets speeds this way on a phone of this chip |
| What a register holds: the level last asked for | the same | strong. What it holds before anybody wrote to it is **not known**: step 1 shows it |
| The tables: service 0x0e of the CPM, their form | Google's modules, omamobile's kernel | strong: theirs ran on a phone, ours not |
| The steps and their voltages on this very phone | nobody: the tree has two sets, for two revisions of the chip | step 1 shows them |
| The limits of step 3 | the stock tree's `soft_min_freq` and `soft_max_freq` | certain |
| The limits of step 4 | the stock vendor image's `powerhint.json`; read by p10-reader, the one of us who opens vendor files | certain that they are in it |
| 5.2 A: the lower battery current at which stock begins to slow the phone down | the stock tree's `google-mitigation`, `batoilo_trig_lvl` 5200 | certain that it is there; that the unit is mA is read off its size |
| 40 to 103 °C in two seconds | omamobile's load test (their pull request 1545) | measured on a Tensor G5 phone |
| The CPM lowers the clocks by itself when hot | omamobile's kernel counts its notices | certain that it does, not from which temperature or how far. Whether the register then shows it is **not known** |
| What a core uses at each speed | the stock tree's `pixel-em`, its first profile | an estimate by Google for its scheduler, not a measurement of ours |

Stock tree and image: CP3A.261005.005. The GPL-2.0 files were read for facts, no code taken.

## The ceiling

It is worked out 25 times a second from what [the thermal driver](pixel10-thermal.md) reads four to ten times a second:

| What is known | The most a group may do |
|---|---|
| under 60 °C | the limit of the step asked for |
| 60 to 80 °C | in a straight line from that limit down to the lowest useful speed |
| 80 °C and over | the lowest useful speed |
| thermal pressure 1 (moderate: a sensor of the board or the battery is warm) | the safe speed |
| thermal pressure 2 or 3 | the lowest useful speed |
| **no temperature**: no driver, no zone that answers, or no new reading for half a second | the safe speed; the lowest if the last word was "hot" |

- It **falls at once and rises one step at a time**, and only with a new reading that allows it. A sensor that stops answering never raises it.
- After the CPM's own notice that it lowered a clock nothing rises for a second. A register found at a slower level than the one
  written there is the new ceiling and is **not written over**.
- The thermal driver's first level is 85 °C. This ceiling is at the bottom by 80, so slowing down comes before resting cores.

**Who does what.** The thermal driver owns the temperatures, which cores rest, and the shutdown. This one owns the four registers and nothing
else: it never rests a core. It asks for the hottest reading, the pressure and a count of readings through one call,
`hakios_thermal_state()` in [`hakios.thermal_provider.h`](../drivers/power/thermal/hakios.thermal_provider.h). The count is how it knows
that the readings have stopped.

**Why 1200 MHz is the safe speed.** By `pixel-em`, eight busy cores use about 18 W at full speed, 3.2 W at the stock tree's limits and
1.5 W at 1200 MHz. 18 W and 32 °C a second make about 0.6 joule a degree. With the cooling guessed from
omamobile's phone, 1.5 W settles under 60 °C. The guess is rough, so that is a reason for the first try and no promise.

In the same model, eight busy cores with every limit lifted (step 4) settle at 70 °C and 1.7 GHz each. **That is arithmetic about a
made-up phone.** What it shows is that the rule does not swing or run away at the rise that was measured.

## The battery, at step 4

A cell that is nearly empty, old or cold gives way under a sudden load, and the phone goes out. So step 4 keeps **step 3's limits until
the battery's gauge says it can carry more** ([`hakios.lga_speed_battery.h`](../drivers/power/cpufreq/lga/hakios.lga_speed_battery.h)). Without
the gauge's driver (`lga_spmi=2 max77779=2`) that is for ever. The gauge is asked once a second, through the call iOS's own power source uses.

| | To get Android's limits: all of it, for a minute on end | Lost with the first report of |
|---|---|---|
| Charge | 50% or more | under 40% |
| Voltage | 3.8 V or more | under 3.6 V |
| Battery's temperature | 10 °C or more | under 5 °C |
| Current drawn from it | less than 5.2 A | 5.2 A or more |
| The gauge | answers | has given nothing for two minutes |

**Only the 5.2 A is stock's. The other numbers and the minute are our choice**, meant to be careful, and measured by nobody.

**What it cannot do.** It keeps a weak battery from being asked at all. It does not catch a peak out of a good one: the gauge is read every five
seconds, and a gauge that falls silent counts as silent only after two minutes. Stock has a circuit for the peaks; its trip levels are not read or used here. And
the margin is thin: by the table above eight busy cores use 18 W at full speed, which at 3.6 V is 5 A before the screen and the rest. The temperature
ceiling ends that within seconds, but not the first moment. That is why step 4 is tried last, and with `lga_cpufreq_max=` first.

## Which speed for which load

The Galaxy S9's law, the same file ([`hakios.scion_gov.c`](../drivers/power/cpufreq/hakios.scion_gov.c), its `scion_rate()`): the speed at which the
group's busiest core would be 60% busy; up at once, down only after 300 ms, to the most any of that time wanted. Every 40 ms. The S9's
other half (cores taken offline for the fastest speeds, the floor under a finger) is not used here: see [what is missing](#what-is-missing).

The driver's thread runs above every ordinary thread, so that a full load cannot keep it from slowing down.

## When something is not as expected

- One table missing, out of order, or with a step no CPU runs at: said in the log, and **no group's speed is set in that run**.
- A register that holds no usable level at the start: the same.
- A register that does not keep what is written, eight times in a row, or that turns to something else: said, the other groups put at the safe speed at most, and
  the driver stops.
- Not a Pixel 10 (QEMU's phone): nothing is read or mapped.

## Trying it

One step at a time, each from a cool phone, with the log read before the next. Everything needs `lga_cpm=3`.

1. **`lga_cpm=3 lga_cpufreq=1`**: reads, writes nothing. Two seconds after the start each group's table, the level its register holds, the
   speed a core of it really runs at (measured) and the limits. Before going on: four tables, in order, 0 the fastest, no step over 3.8 GHz; each
   register's level a place in its table; and the measured speed close to that level's. **If the last two do not agree, stop here.**
2. `lga_cpm=3 lga_thermal=2 lga_cpufreq=2`: no group over 1200 MHz, and none faster than it was found. `lga_cpufreq_log=5` writes a line every five seconds with what
   is asked for and what a core runs at; the two have to follow each other. **The first step that writes.** Without `lga_thermal=2` it works too, blind.
3. `lga_cpufreq=3`: the speed follows the load, up to the stock tree's limits. A minute of full load on one core, then on all. Watch that
   the temperature settles.
4. `lga_spmi=2 max77779=2 lga_cpufreq=4`: up to Android's limits, first with `lga_cpufreq_max=2000`, then `2600`, then without. The battery well
   charged and warm. A minute after the gauge's first good report the log says `the battery: good`; until then it is step 3.

`lga_cpufreq_max=MHz` lowers every limit and lifts none.

    lga_cpufreq: cpu0: cores 0 to 1, 14 usable speeds of 15, asked for level 9, 1036 MHz; a core runs at 1036 MHz; floor 422, safe 1036, limit 1036 MHz
    lga_cpufreq: warm, 66 C; cpu0 1286 of 1459 MHz, load 58%, runs at 1286; ...; 212 changes, lowered by others 3 times

(Made up, to show the form.)

## How it was tested

- `tools/lga-cpufreq-test.sh`: the rules alone, then the driver's own source on a made-up phone with registers, tables, a load, a thermal
  driver and a chip that heats: 39 scenes, among them a sensor that stops while hot, a battery that falls low, sags, gets cold or loses its gauge, a CPM that lowers a group, a register that ignores
  writes or breaks, and two minutes of full load. Every write of every scene is checked to be a usable level. Then fifty-eight mistakes, one at a
  time in a copy; each is caught.
- `tools/lga-cpm-test.sh`: the question for the tables against a model of the CPM.
- The whole iOS 27 kernel built for the Pixel 10 and for the Galaxy S9, which shares the law, and the
  Pixel 10's booted in QEMU. QEMU has none of these registers: that shows only that the kernel starts and the driver keeps away.

## What only a phone can answer

- What the registers hold when the boot loader hands over, and how fast the cores then run.
- Whether the register shows it when the CPM lowers a clock, or only the measured speed does.
- How fast the chip really heats and settles at each limit, in its case, with the screen on.
- Whether the 60 to 80 °C line is too careful: stock goes on to about 95 °C.
- How far the battery's voltage falls at step 4, and whether 3.8 V and 50% are enough or too careful.
- Whether a speed set for a group whose cores all rest is taken.

## What is missing

- **A finger does not raise the speed.** The S9 has a floor for touch and frames; the fork's stub for it does nothing on this phone. Until then the first
  40 ms after a touch are slow.
- The shared cache's clock (400 to 2188 MHz) and the memory's stay as they are. Stock raises them with the cores; without that a fast core may wait for memory.
- The scheduler is not told that the three kinds of core differ in speed.
