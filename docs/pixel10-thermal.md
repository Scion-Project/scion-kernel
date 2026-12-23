# The Pixel 10's temperatures, and what is done when it is hot

State: written, tested on a computer and booted with the whole iOS 27 kernel in QEMU, **not run on a phone**. Off by default
(`lga_thermal=`).

The Tensor G5's temperature sensors do not belong to the main processor. They, the board's thermistors and the governor that
lowers the clocks when it is hot all belong to the chip's power-management processor, the **CPM**. Android's kernel only asks it
for temperatures and sends it settings at start-up, through the same mailbox this kernel already uses for power
(`lga_cpm=3`). So this driver asks too. It changes no clock itself: [pixel10-cpu-speed.md](pixel10-cpu-speed.md) does (`lga_cpufreq=`, off by
default too), and takes its ceiling from these readings. When it is hot this one leaves
the largest cores idle, tells iOS, and at the stock limit shuts the phone down.

**With this driver off nothing in this kernel protects the phone**: not a core rests and nothing is shut down. Then there is
only what the firmware does by itself, see [below](#what-the-hardware-does-behind-it).

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| Who owns the sensors | the CPM: no register of a sensor is in the tree, only the mailbox service 0x15 | the stock device tree (`thermal_cpm_mbox`) and Google's modules | certain |
| The question | command 1 a zone, 9 a thermistor; the answer a status and 16 bits; asked as number 0x6f | Google's modules (`thermal_cpm_mbox.h`, `thermal_msg_helper.c`); omamobile's kernel asks the same way | strong: theirs ran on a phone, ours not |
| An answer without a temperature | any status but 0. The GPU's sensor gave −31 at first and −3 later on every boot, and −3 after the phone had slept; the next question may be answered | omamobile's kernel (its commit messages) | certain for their phone (`rango`) |
| How fast it gets hot | eight cores at full load: the mid cores' zone from 40 to 103 °C in about two seconds | omamobile's test, stopped by hand | measured on a Tensor G5 phone |
| The zones | 0 BIG, 1 BIG_MID, 2 MID, 3 LITTLE, 4 GPU, 5 TPU, 6 AUR, 7 ISP, 8 MEM, 9 AOC | the stock tree (`/thermal-zones`, `/tmu_thermal`) | certain |
| Which cores are which | 0 and 1 little, 2 to 4 mid, 5 and 6 big-mid, 7 big | the stock tree (`cpu-map` and the zones' cooling devices) | certain |
| Their trip points | eight a zone, table below; the last, 115 °C, is "hot"; none is "critical" | the stock tree | certain |
| The thermistors | channels 0 to 7: rfpa, quiet, charging, usb_pwr, flash, disp0, north, soc_therm | the overlays of this phone's boards (ids 0x70302 to 0x70306) | certain |
| The one critical point | soc_therm: critical 80 °C, hot 85, passive 125. The other thermistors have 125 alone | the same | certain |
| A thermistor's degrees | R / (R + 49.9 kΩ) of 65536, R = 100 kΩ at 25 °C, B = 4250 | a fit of ours to eight pairs in Google's module, each met to a degree | good; the resistor's value is inferred |
| When the thermistors are measured | Android sends "enable" at each start of its driver | Google's modules | certain that it does; not known whether they read without it |
| What the CPM does by itself | it lowers the CPU clusters' highest clocks when hot and sends a notice each time (type 3 to number 0x6f; about 200 a minute under load); types 1 and 2 are the GPU's and TPU's clocks and the thermistors | omamobile's kernel, which sends the CPM no settings | certain that it does; **from which temperature, and whether it is enough, is not known** |
| The hardware's own limit | Android arms a "fault trip" for the thermistors through the CPM | Google's modules | certain that it exists for the thermistors; one for the zones is not in what is published |
| The battery | its gauge's reading; the stock charger's limits 46, 48 and 55 °C | [`hakios.max77779.c`](../drivers/power/max77779/hakios.max77779.c); the stock tree (`google,chg-temp-limits`) | certain |
| How warm the phone is in the hand | the largest of five weighted sums of the eight thermistors; Android mixes a small neural network in, and from 55 °C up these sums decide alone | Android's settings for its thermal service (build CP4A.261205.008.B3) | certain as numbers; that the sums are enough for a driver is inferred |
| Android's limits there | 39, 43, 45, 46.5, 52 °C, shutdown at 55; the battery's shutdown at 60 | the same | certain |

Stock tree and image: CP3A.261005.005. Google's modules: `perf/thermal` of the published GPL-2.0 kernel. omamobile: a mainline Linux
for phones of this chip, GPL-2.0 (`google_lga_tmu.c` and its history, `DominicBoettger/linux-omamobile` 2bf71ae7; the load test is
in the text of omamobile's pull request 1545). Both read for facts, nothing copied. The last two
rows were read from the phone's own settings files, plain text, by a separate reader; no program was opened.

## The points

The zones' numbers are not written down a second time in the driver: it takes them from the table that was read out of the
stock tree ([`hakios.cpm_thermal_stock.h`](../drivers/soc/lga/cpm/hakios.cpm_thermal_stock.h)).

| Sensor | 1 moderate | 2 heavy | 3 trapping | shut down | From |
|---|---|---|---|---|---|
| BIG | 85 | 95 | 102 | 115 | stock trips 3, 4, 7 and 8 |
| BIG_MID, MID | 90 | 100 | 105 | 115 | the same |
| LITTLE | 97 | 100 | 105 | 115 | the same |
| GPU, TPU, AUR | 95 | 100 | 105 | 115 | the same |
| ISP, MEM, AOC | 90 | 95 | 105 | 115 | the same |
| soc_therm | 65 | 70 | 75 | 80 | 80 is stock's critical point; **the three under it are our choice**, the tree has none |
| skin (the surface) | 43 | 45 | 52 | 55 | Android's "moderate", "severe", "emergency" and "shutdown" |
| battery | 46 | 48 | 55 | 60 | the charger's stock limits; Android's shutdown |
| the other seven thermistors | | | | none | shown only |

The skin is what stock keeps down in daily use: far under the 80 °C of soc_therm. It needs all eight thermistors, so with one of
them missing it is lost, see [below](#a-reading-that-is-wrong). **Until any of them reads (step 3 below) the phone's surface is not watched.**

In stock the third trip is where throttling starts, the fourth what the governor aims at, the seventh is called "dfs".

## What is done

| Level | iOS | The cores |
|---|---|---|
| 0 | nominal | all |
| 1 | moderate | the big one (7) idle |
| 2 | heavy | the three largest (5, 6, 7) idle |
| 3 | trapping | two left |

- A level begins at the first reading at its point. It is left one at a time, after 30 seconds at that level and ten in a row
  5 °C under the point (2 °C for the skin and the battery; stock has 1.9): the Galaxy S9's rule, now shared with it
  ([`hakios.thermal_ladder.h`](../drivers/power/thermal/hakios.thermal_ladder.h)).
- A core is left idle by asking the scheduler not to use it, the same call the S9 makes. It is not switched off. The core the
  kernel started on always stays, and two always work.
- **The shutdown** takes three believed readings in a row at the point, from one sensor: for a zone of the cores 0.2 s from the first to the
  third, for the skin, soc_therm and the battery, which are asked once a second, two seconds. A round that does not ask a sensor
  does not count for it. Two seconds are nothing to a board or a battery. iOS is then shut down in order (every
  process told, disks written) and the phone switched off by PSCI. If that hangs for a minute, it is switched off anyway.
- **The cut-off**: a zone of the chip at 120 °C twice in a row, with another at 60 °C or more, switches the phone off on the spot by
  PSCI, with nothing written; a restart is asked for if the firmware does not take that. Shutting down in order takes seconds that the chip may not have. The
  number is our choice, five over stock's last point, where the shutdown in order was given already.

### Fast enough?

40 to 103 °C in two seconds is 32 °C a second. One reading a second, as on the S9, would be far too slow, and a rule against jumps
would take the real rise for a broken sensor. So the zones of the cores and of the GPU are asked **every 250 ms, and every 100 ms** once
one of them is at 60 °C, gives nothing, or a level holds. The other sensors are asked once a second.

At that rise, with nothing cooling the chip, the test finds for every moment the load can begin: **each level at the first reading
after its point (at most 0.1 s and 4 °C later), the order to shut down 0.3 s after 115 °C, off 0.2 s after 120 °C (before 127), and no reading rejected.** From 85 °C, where
the big core is told to rest, to 115 °C it takes one second at that rise; whether resting cores slows it enough is for the phone to
show. It is a blunt tool: the zone that got hottest was the mid cores', and those rest only at level 3.

The price is five questions to the CPM ten times a second while warm. The driver waits for each in steps of 0.1 ms, so about one per
cent of a core if the CPM answers at once.

### A reading that is wrong

- No answer, 0 °C or less from a zone, over 150 °C (130 for a thermistor), or a jump of more than 25 °C from one reading to the next (15 for a thermistor) is **not believed**. It is never
  taken for cool: the level the sensor last justified stays, and after three in a row the level is at least 2 until it reads
  again. The temperature published is then "none", not the last one.
- It does not shut the phone down either. A believed reading at the limit also needs **one other zone of the chip at 45 °C or
  more**: the zones are one piece of silicon, so one at 115 beside nine cool ones is a broken sensor. The level stays 3 and the log says
  so. If no other zone can be read, the one is believed.
- **The battery follows that rule too, and Android's does not**: one that gets hot by itself in a cool phone, the chip under 45 °C, holds
  level 3 at 60 °C and does not shut the phone down.
- **One broken thermistor** neither shuts the phone down nor hides that it is hot. 45 °C is no test there, as a chip at work is always
  that warm. So, all three numbers our own choice:
  - soc_therm shuts the phone down only if a zone of the chip, which is what heats it, is at most 20 °C cooler than it.
  - The surface's sums give one thermistor up to 53 hundredths. For the shutdown the sum has to reach 55 °C also with the hottest
    thermistor counted as no more than 10 °C over the next one (soc_therm is not the next one: it is hotter than the rest as a rule). The
    levels do not ask for that: one stuck at 125 °C holds level 3, and the log says it is not believed.
  - One that reads far too cold counts as 10 °C under the next coldest. In a phone at 60 °C all over that leaves at least 59.5.
  - With one missing the surface is lost and the level at least 2, from the start too if any other thermistor reads. If the sums reach
    45 °C even with the missing one at 10 °C under the coldest, that is the reading, and it can shut the phone down.
  - The price: a real hot spot under a single thermistor, more than 10 °C over all the others, does not shut the phone down at 55 °C.
    It holds level 3. And with the others at 50 °C already, one stuck hot is enough. **Two broken thermistors at a time, or a battery gauge that is wrong, are not covered.**
- A block the CPM says is off, or whose sensor "is not ready" or "in no state to be read" (the GPU, the TPU when they rest), has no
  temperature and is left out, and is asked again each time. If it was hot, its level is still held for its 30 seconds. A core's zone
  is never left out.

### What the hardware does behind it

The CPM's own throttling and the trips in hardware are separate from all this. Nothing here changes or switches off either.

- The CPM lowers the CPU's clocks by itself when hot, without any setting from the kernel. This is known from omamobile's kernel
  alone. In the same people's load test the chip still reached 103 °C, and it was stopped by hand, so nobody saw where it would
  have ended. The log here counts the CPM's notices ("the CPM has changed the CPU's clock limits N times").
- A trip in hardware for the chip's zones is not in anything published. The one for the thermistors Android arms itself.
- So **do not count on the firmware alone** for a long load on all cores.

These notices also shared the way of every other answer of the CPM, where they could push out the one that ends a power-up. They are now
counted and set aside. With no driver asking the CPM anything nobody takes them out of the mailbox; what the CPM does when it is
full is not known.

`lga_thermal_stop=` and `lga_thermal_cut=` can only lower a limit. No command that makes up a temperature, switches a sensor off or moves a hardware trip is in this kernel.

## iOS and tools

The driver registers with the shared provider ([`hakios.thermal_provider.h`](../drivers/power/thermal/hakios.thermal_provider.h)), so a tool
reads the same names as on the other phones: `kern.hakios.thermal_max_mc`, `thermal_hottest`, `thermal_sensors`, `thermal_reads`; new are
`thermal_running`, `thermal_pressure` and `thermal`, a table of every sensor and its points. Those three are what
`userland/src/thermald.c` has always asked for: it passes the pressure on to iOS as `com.apple.system.thermalpressurelevel`, and
`thermald show` prints the table. **`thermald` has to be in the phone's system image and started**, or iOS is not told.
The Galaxy S9 does not register a pressure, so its three names read 0, 0 and nothing.

## Trying it

Everything needs `lga_cpm=3`, and `max77779=2 lga_spmi=2` for the battery's temperature. One step at a time, each from a cool phone, with the log read
before the next:

1. `lga_cpm=3 lga_thermal=1`: one question to each sensor, a second after the start. Expected: ten zones between 25 and 60 °C. Asking changes
   nothing in the CPM. A sensor that is refused is named with the reason. *If the CPM never answers this service, its mailbox stops for every driver
   until the next start*: that is why nothing is on by default. Stop here in that case.
2. `lga_thermal=2`: the readings, the pressure, the idle cores, the shutdown. Leave it for ten minutes: the `lga_thermal:` line a minute
   should move with the load, and no sensor be called lost. Begin with few cores (`cpus=2`, then 4), and keep all eight at full load for
   a second or two only, with the log read after it.
3. `lga_thermal=2 lga_thermal_stop=50`, on a phone doing work: it shuts down in order at 50 °C. This tries the last line of defence without a hot phone.
4. `lga_thermal=3`: the first step that sends something, "measure the thermistors", as Android does. Now `soc_therm` and the others should read; compare
   with a thermometer or Android's values for the same state (`skin` against Android's `VIRTUAL-SKIN`). If they already read at step 1, this step is not needed.
5. `lga_thermal=4`: the CPM is given the stock tree's settings, zone by zone, so that it lowers the clocks. Each zone's answer is in the log. Only
   after 1 to 4.

**`lga_thermal_watch=1`**, with any step from 2 on, writes a line a second for these runs:

    lga_thermal: watch 12: BIG=61 BIG_MID=58 MID=57 LITTLE=55 GPU=48 TPU=? AUR=? ISP=46 MEM=47 AOC=46 skin=36; idle 0:97 1:99 2:- ... 7:-; level 0

Each zone's highest reading in that second and the surface's (`?` none; it is asked once a second), and per core of the chip the per cent of it that was idle (`-` not running). A core
that should have nothing to do and shows a low number is spinning, and eight of those are full load. "Idle" is what the scheduler counts: a
core whose WFI returns at once, again and again, still counts as idle, so **watch the temperature as well**: it should settle, not climb.
Before eight cores: one core, then two for 20 seconds, and only if the lines show idle cores and a temperature that settles.

`lga_thermal_park=0` keeps every core in use, to tell a scheduling problem from a thermal one.

For daily use on iOS 27 step 3 is the least, as the surface's limit is the one that counts, and 4 the aim: idle cores are a blunt tool, and clocks are what stock uses.

## Tested, and what that does not show

| | What |
|---|---|
| `tools/lga-thermal-test.sh` | the rules, the thermistors, the cores; the driver as it stands with the shared provider on a made-up phone, fourteen boots, one of them with 40 to 103 °C in two seconds and on; 102 planted mistakes, all caught |
| `tools/lga-cpm-test.sh` | the questions and the stock settings against a model of the CPM, also with its own notices in between; 74 mistakes in all, all caught |
| `tools/thermal-gov-test.sh` | the S9's governor does to the letter what it did before the split: three hashes over runs of its output, taken from the old code |
| QEMU, whole FRANKEL iOS 27 kernel, eight cores | it links and starts. With no CPM there: every sensor missing, level 2, three cores left idle, the line a second with every core 98 to 100 % idle, the system goes on. **With the sensors' answers replaced by made-up ones (a throwaway change, not in the repository)**, four runs. The first, with an older and slower version: levels 1, 2, 3 and their cores idle, at 116 °C three readings, disks written and unmounted, power off by PSCI. With this version: *a chip that heats 20 °C a second from 90 °C on*: the levels at 85, 96 and 103 °C, 1, 3 and 6 cores idle, then "FAR TOO HOT: BIG at 126.0 C" and off by PSCI at once (the emulator is slow, so its readings came further apart than on a phone). *A board that heats 1 °C a second, the chip at 58*: the skin's levels at 43.3, 46.3 and 52.2 °C, the shutdown in order begun at 59.6 °C. It ended in a panic there, not in a power-off, because the test program in place of launchd does not live through the signal. *One thermistor stuck at 100 °C, the rest of the board at 32 and the chip at 40*: level 3 for three minutes, "not believed" in the log, and the phone stayed on. These runs also showed the kernel's console cutting a line off at 255 characters: the list of every sensor is now two lines |

QEMU had a small test program in place of iOS, and `thermald` was not in it. The model of the CPM was written from the same description as
the code: **what both have wrong, no test here can show.** The battery's shutdown has only run in the test on a computer.

## What only a phone can answer

- Does the CPM answer this service to this kernel, and under Android's number 0x6f?
- From which temperature does it lower the clocks without the stock settings, and how far? Is there a trip in hardware behind it?
- Does resting cores stop the rise at full load? (Not known; this is the first thing to look at.)
- Does the zone of a core that sleeps answer, or say "off"? Off counts as missing here and would hold level 2, for good if it
  is the resting big core's own.
- Do the thermistors read before "enable"? Is the fit of their degrees right? Are all eight there? One that never answers holds level 2.
- Is a zone at 0 °C possible in the cold? It would count as missing.
- 33 questions a second when cool and 63 when warm share the mailbox with every other driver: does it matter, for them or for the battery?

## Not done

- **Clocks.** The CPU's have a driver of their own, [pixel10-cpu-speed.md](pixel10-cpu-speed.md) (`lga_cpufreq=`, off by default), whose ceiling falls from 60 °C on; with
  it off only the CPM's own governor (step 4) lowers them. Nothing in this repository sets the GPU's.
- The CPM keeps what it caps each cluster to in memory it shares (service 0x15, command 12, section 3). Only the notices are counted here.
- The BIG zone's table of temperatures and clocks, which stock also sends: this kernel does not have it, and the bit that asks for it is left out.
- The thermistors' hardware fault trip is not armed. Android's kernel arms it.
- The GPU's power and the display's brightness are not touched. When the GPU draws, its driver can ask `hakios_thermal_max_mc()`.
- From 37 °C at the surface stock also has the CPM throttle every zone 10 °C earlier (the tree's `junction-offset`). Step 4 sends the settings without it.
- At 52 °C at the surface stock caps the clocks (little 268 MHz, mid 307, GPU 198); here two cores are left instead. Its power budgets from 36 °C up have nothing in their place.
- Charging is not slowed or stopped by heat here, and the USB socket's own rule (stock stops the current when the socket is hotter than 52 and 57 °C) is not there.
- The modem's and the display's own sensors.
