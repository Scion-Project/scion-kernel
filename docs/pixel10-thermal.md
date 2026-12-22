# The Pixel 10's temperatures, and what is done when it is hot

State: written, tested on a computer and booted with the whole iOS 27 kernel in QEMU, **not run on a phone**. Off by default
(`lga_thermal=`).

The Tensor G5's temperature sensors do not belong to the main processor. They, the board's thermistors and the governor that
lowers the clocks when it is hot all belong to the chip's power-management processor, the **CPM**. Android's kernel only asks it
for temperatures and sends it settings at start-up, through the same mailbox this kernel already uses for power
(`lga_cpm=3`). So this driver asks too. **This kernel has no way to change a clock on this phone.** When it is hot it leaves
the largest cores idle, tells iOS, and at the stock limit shuts the phone down.

## How sure each fact is

| Fact | Value | From | How sure |
|---|---|---|---|
| Who owns the sensors | the CPM: no register of a sensor is in the tree, only the mailbox service 0x15 | the stock device tree (`thermal_cpm_mbox`) and Google's modules | certain |
| The question | command 1 a zone, 9 a thermistor; the answer a status and 16 bits; asked as number 0x6f | Google's modules (`thermal_cpm_mbox.h`, `thermal_msg_helper.c`) | strong, not seen on a phone |
| The zones | 0 BIG, 1 BIG_MID, 2 MID, 3 LITTLE, 4 GPU, 5 TPU, 6 AUR, 7 ISP, 8 MEM, 9 AOC | the stock tree (`/thermal-zones`, `/tmu_thermal`) | certain |
| Which cores are which | 0 and 1 little, 2 to 4 mid, 5 and 6 big-mid, 7 big | the stock tree (`cpu-map` and the zones' cooling devices) | certain |
| Their trip points | eight a zone, table below; the last, 115 °C, is "hot"; none is "critical" | the stock tree | certain |
| The thermistors | channels 0 to 7: rfpa, quiet, charging, usb_pwr, flash, disp0, north, soc_therm | the overlays of this phone's boards (ids 0x70302 to 0x70306) | certain |
| The one critical point | soc_therm: critical 80 °C, hot 85, passive 125. The other thermistors have 125 alone | the same | certain |
| A thermistor's degrees | R / (R + 49.9 kΩ) of 65536, R = 100 kΩ at 25 °C, B = 4250 | a fit of ours to eight pairs in Google's module, each met to a degree | good; the resistor's value is inferred |
| When the thermistors are measured | Android sends "enable" at each start of its driver | Google's modules | certain that it does; not known whether they read without it |
| What the CPM does by itself | with a zone's settings it lowers that zone's clocks (a PI controller for the CPU, GPU and TPU) | the stock tree and Google's modules | certain with the settings; what it does without them is not known |
| The hardware's own limit | Android arms a "fault trip" for the thermistors through the CPM | Google's modules | certain that it exists for the thermistors; one for the zones is not in what is published |
| The battery | its gauge's reading; the stock charger's limits 46, 48 and 55 °C | [`hakios.max77779.c`](../drivers/power/max77779/hakios.max77779.c); the stock tree (`google,chg-temp-limits`) | certain |

Stock tree and image: CP3A.261005.005. Google's modules: `perf/thermal` of the published GPL-2.0 kernel, read for facts, nothing
copied. Nothing here comes from a closed file.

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
| battery | 46 | 48 | 55 | none | the charger's stock limits |
| the other seven thermistors | | | | none | shown only |

In stock the third trip is where throttling starts, the fourth what the governor aims at, the seventh is called "dfs".

## What is done

| Level | iOS | The cores |
|---|---|---|
| 0 | nominal | all |
| 1 | moderate | all |
| 2 | heavy | the big one (7) idle |
| 3 | trapping | the three largest (5, 6, 7) idle |

- A level begins at the first reading at its point. It is left one at a time, after 30 readings at that level and ten in a row
  5 °C under the point: the Galaxy S9's rule, now shared with it
  ([`hakios.thermal_ladder.h`](../drivers/power/thermal/hakios.thermal_ladder.h)).
- A core is left idle by asking the scheduler not to use it, the same call the S9 makes. It is not switched off. The core the
  kernel started on always stays, and two always work.
- **The shutdown** takes three believed readings in a row at the point, from one sensor. iOS is then shut down in order (every
  process told, disks written) and the phone switched off by PSCI. If that hangs for a minute, it is switched off anyway.

### A reading that is wrong

- No answer, 0 °C or less from a zone, over 125 °C, or a jump of more than 25 °C in a second (15 for a thermistor) is **not believed**. It is never
  taken for cool: the level the sensor last justified stays, and after three in a row the level is at least 2 until it reads
  again. The temperature published is then "none", not the last one.
- It does not shut the phone down either. A believed reading at the limit also needs **one other zone of the chip at 45 °C or
  more**: the zones are one piece of silicon, so one at 115 beside nine cool ones is a broken sensor. The level stays 3 and the log says
  so. If no other zone can be read, the one is believed.
- A block the CPM says is off (the GPU, the TPU) has no temperature and is left out. A core's zone never is.

### What the hardware does behind it

The CPM's own throttling and the trips in hardware are separate from all this. Nothing here reads, changes or switches off either.
`lga_thermal_stop=` can only lower a limit. No command that makes up a temperature, switches a sensor off or moves a hardware trip is in this kernel.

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

1. `lga_cpm=3 lga_thermal=1`: one question to each sensor, five seconds after the start. Expected: ten zones between 25 and 60 °C. Asking changes
   nothing in the CPM. A sensor that is refused is named with the reason. *If the CPM never answers this service, its mailbox stops for every driver
   until the next start*: that is why nothing is on by default. Stop here in that case.
2. `lga_thermal=2`: a reading a second, the pressure, the idle cores, the shutdown. Leave it for ten minutes: the `lga_thermal:` line a minute
   should move with the load, and no sensor be called lost.
3. `lga_thermal=2 lga_thermal_stop=50`, on a phone doing work: it shuts down in order at 50 °C. This tries the last line of defence without a hot phone.
4. `lga_thermal=3`: the first step that sends something, "measure the thermistors", as Android does. Now `soc_therm` and the others should read; compare
   with a thermometer or Android's values for the same state. If they already read at step 1, this step is not needed.
5. `lga_thermal=4`: the CPM is given the stock tree's settings, zone by zone, so that it lowers the clocks. Each zone's answer is in the log. Only
   after 1 to 4.

`lga_thermal_park=0` keeps every core in use, to tell a scheduling problem from a thermal one.

For daily use on iOS 27 step 2 is the least, and 4 the aim: idle cores are a blunt tool, and clocks are what stock uses.

## Tested, and what that does not show

| | What |
|---|---|
| `tools/lga-thermal-test.sh` | the rules, the thermistors, the cores; the driver as it stands with the shared provider on a made-up phone, nine boots; 59 planted mistakes, all caught |
| `tools/lga-cpm-test.sh` | the questions and the stock settings against a model of the CPM; 43 mistakes, all caught |
| `tools/thermal-gov-test.sh` | the S9's governor does to the letter what it did before the split: three hashes over runs of its output, taken from the old code |
| QEMU, whole FRANKEL iOS 27 kernel, eight cores | it links and starts. With no CPM there: every sensor missing, level 2, a core left idle, the system goes on. **With the CPM's answers replaced by a made-up heating chip (a throwaway change, not in the repository)**: levels 1, 2, 3, one and then three cores idle, at 116 °C three readings, disks written and unmounted, power off by PSCI |

QEMU had a small test program in place of iOS, and `thermald` was not in it. The model of the CPM was written from the same description as
the code: **what both have wrong, no test here can show.**

## What only a phone can answer

- Does the CPM answer this service to this kernel, and under Android's number 0x6f?
- What does it do without the stock settings: keep the boot loader's, or throttle nothing until its hardware limit?
- Does the zone of a core that sleeps answer, or say "off"? Off counts as missing here and would hold level 2.
- Do the thermistors read before "enable"? Is the fit of their degrees right?
- Is a zone at 0 °C possible in the cold? It would count as missing.
- About 18 questions a second share the mailbox with every other driver: does it matter, for them or for the battery?

## Not done

- **Clocks.** Nothing in this repository sets the Pixel's CPU or GPU clock. The CPM's own governor (step 4) is the way stock does it.
- The BIG zone's table of temperatures and clocks, which stock also sends: this kernel does not have it, and the bit that asks for it is left out.
- The thermistors' hardware fault trip is not armed. Android's kernel arms it.
- The GPU's power and the display's brightness are not touched. When the GPU draws, its driver can ask `hakios_thermal_max_mc()`.
- Android's limits for the temperature of the phone's surface are in its vendor files, not in the device tree, and are not used.
- The modem's and the display's own sensors.
