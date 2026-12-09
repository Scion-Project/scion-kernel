# The Galaxy S9's thermal governor under iOS 27 (9 December 2026; built and host-tested, NOT run on a phone)

Scion's iOS 27 kernel already cooled the Exynos 9810 in three separate places. This page explains what each did and what
was missing. It then describes the governor added on top of them (`thermgov=`; **log-only by default, `thermgov=2`, until a phone has run it**: it steps and says its levels but caps nothing; `thermgov=1` applies the caps) and the reasons for its
numbers. It also lists its boot arguments, sysctls and log lines, and what it costs.

The rule is the plain C header [`drivers/power/exynos/hakios.thermal_gov.h`](../../drivers/power/exynos/hakios.thermal_gov.h),
which `profiles/ios-27.copy` copies to `bsd/sys/`. It is tested on the host by
[`tools/thermal_gov_test.c`](../../tools/thermal_gov_test.c) (`sh tools/thermal-gov-test.sh`, a step of `check.yml`). The
fork's `bsd/dev/hakios.exynos_tmu.c` steps the rule with every TMU reading. `hakios.exynos_cpufreq.c` applies the CPU caps
and `starlte_gpu.c` applies the GPU cap.

**Not run on a phone.** The rule has passed 6.7 million host checks. The four fork files compile with the kernel's own
flags. Nothing of it has run on an S9. The phone steps are in the owner's notes (phone-tests-1209-thermal.md).

## What there was before

| Where | What | From |
|---|---|---|
| `hakios.exynos_cpufreq.c`, `cool()` | M3s one level down a second from 83 C, A55s from 76 C; back up 5 C under; lowest level at 96 C | Samsung's control temperatures (BIG 83, LITTLE 76) |
| `starlte_gpu.c`, `starlte_gpu_thermal()` | GPU capped at 455 MHz from 85 C, 260 MHz from 95 C, 5 C hysteresis (`stargpu_cool=`) | Samsung's G3D table |
| `hakios.exynos_tmu.c`, step 3 | Three readings at or above 110 C (`tmu_stop=`) end the run | |
| `starlte_charger.c` (`sweetchg=1/2`) | Stops charging at a battery of 41.0 C, starts again at 39.0 | Samsung's `swelling_high_temp_block` |

None of these acted before 76 C. The CPU stepping only answers a temperature that is already over its trip. So under a
long load the SoC settled at 82–86 C, which the iOS 27 runs measured (1690/1586 MHz samples at 82–86 C). Nothing looked at
the battery except the charger. `kern.hakios.thermal_max_mc`, which tooling (PR 462's 70 C limit) reads, did not exist in
the iOS 27 kernel. The TMU driver now publishes it with the same meaning as `kern.hakios.temp.max_mc`: the hottest zone
read, in millidegrees.

## What the governor does

It works on the hottest TMU zone and, when the charger is reading it, the battery thermistor (read only: no charger,
fuel-gauge or NVM register is written and no charging limit changes). It chooses a **level** from 0 to 5. Each level
caps the clusters from the top, M3s first:

| Level | SoC trip (rise) | Battery trip | M3s ≤ | A55s ≤ | GPU ≤ | M3s parked |
|---|---|---|---|---|---|---|
| 0 | — | — | — | — | — | — |
| 1 | 70 C | 40.0 C | 1586 MHz | — | — | — |
| 2 | 75 C | 42.0 C | 1261 MHz | 1690 MHz | — | — |
| 3 | 80 C | 44.0 C | 962 MHz | 1456 MHz | 455 MHz | — |
| 4 | 85 C | 46.0 C | 650 MHz | 1248 MHz | 455 MHz | — |
| 5 | 95 C | (never) | 650 MHz | 1053 MHz | 260 MHz | only with `thermgov_park=` |

- **Rising is immediate**, and one reading can jump several levels.
- **Falling** is one level at a time, after `thermgov_dwell=` (default 5) readings in a row under the trip less
  `thermgov_hyst=` (5 C; 2.0 C for the battery). Example: level 3 is left at 74.9 C held for five readings, then level 2
  at 69.9 C. The governor cannot oscillate at a trip.
- **Fail-safe, never uncapped.** A reading outside -20…125 C is rejected and counted, and so is a jump of more than 25 C
  per reading. Three readings in a row without a usable SoC value (`thermgov_failsafe=`, default level 3) raise the level
  to at least 3. The same happens if the TMU driver has not stepped the governor for 5 s, because the CPU governor checks
  the age. A missing reading holds the level and never lowers it.
- **Caps only lower.** The cap is a minimum against the existing ceilings (the 1794 MHz OCP rule, `cool()`, the GPU's own
  table). The existing stepping stays.
- **M3s.** `m3off` (the real CPU_OFF of M3s) is held off while the level is above 0. Parking at level 5 is off by
  default. `thermgov_park=1` leaves two M3s to the scheduler and `=2` none, through the same recommended-cores path as
  `gov_policy=3`. Real offlining was left out: it could stop a boot and has never been brought back cleanly under load.
- The 110 C end of the run is unchanged. The top trip must stay under `tmu_stop=`.

### Why these numbers

Samsung's S9 tree (`exynos9810-starlte_eur_open_26.dts`, lineage-24.0; read for facts, none of its code is here):

- **BIG zone.** Switch-on 55 C, control 83 C, alerts 95/100/105/110, hot 115. BIG hotplug out at 96 C, in at 91 C.
- **LITTLE zone.** Alerts 76/81/86/91/96/101.
- **G3D.** Switch-on 78 C, control 88 C. Throttle table 572/546/455/338/260 MHz.
- **Battery.** `swelling_high_temp_block` 41.0/39.0, `mix_high_temp` 42.0/39.0, `chg_high_temp` 46.0/44.0,
  `temp_high_threshold` 50.0/45.0.

Samsung's IPA starts to budget power from 55 C and aims at 83 C on a phone that has a vapour chamber and the One UI power
policy. Scion has neither, and with one-second stepping it was overshooting to 86 C. So the governor:

- caps M3s first from 70 C (between the switch-on and the control point);
- is steep by 80 C (Samsung's control point less margin);
- reaches the floor (M3s at the 650 MHz `cpucl1` minimum Samsung allows) by 85 C;
- uses Samsung's hotplug-out 96 C as the model for the 95 C emergency;
- keeps Samsung's 455 and 260 MHz GPU steps.

The battery trips start at 40 C, one degree before Samsung's swelling block at 41 C, so the SoC heat is cut before the
charger has to stop. They end at 46 C, Samsung's `chg_high_temp`. A hot battery alone never parks cores.

## Boot arguments

| Argument | Default | Meaning |
|---|---|---|
| `thermgov=` | `2` | 0 off; 1 on (caps); 2 steps and logs, caps nothing (the default until a phone has run `thermgov=1`) |
| `thermgov_trips=` | `70,75,80,85,95` | Five SoC trips, C, ascending, 50–105, top under `tmu_stop=` |
| `thermgov_batt=` | `40,42,44,46` | Four battery trips, C (one decimal allowed); `0` ignores the battery |
| `thermgov_hyst=` | `5` | SoC hysteresis, C (1–10) |
| `thermgov_dwell=` | `5` | Readings under the trip before each step down (1–60) |
| `thermgov_failsafe=` | `3` | Level held without a reading (1–5) |
| `thermgov_park=` | `0` | At level 5: 1 parks two M3s, 2 all four |

A value that does not read or does not hold together is logged and the defaults are used. The governor only runs with
`tmu=` (the TMU driver). The CPU caps need `cpufreq_gov=1`, and the start line warns without it. The battery needs
`sweetchg=1` or `2`. The iOS 27 kernel's arguments have no catalogue in `tools/boot-args.py`, which covers the iOS 16.5
fork, so they are listed here, like `ocp_guard=` in [OCP.md](OCP.md).

## Sysctls (read only)

`kern.hakios.thermgov.` `mode`, `level`, `cause` (none, soc, battery, failsafe), `soc_mc`, `battery_dc`, `big_khz`,
`lit_khz`, `gpu_khz` (0: no cap), `m3s`, `changes`, `rejected`, `trips`, `battery_trips`. Also `kern.hakios.thermal_max_mc`.

## Log lines

```
thermgov: on; levels 1-5 from 70,75,80,85,95 C on the hottest zone, 1-4 from 40.0,42.0,44.0,46.0 C on the battery; down a level 5 readings under the trip less 5 C; fail-safe level 3; parking at level 5: off
thermgov: level 0 -> 1 (soc; BIG 70.4 C, battery 31.2 C): M3s <= 1586 MHz, A55s not capped, GPU not capped, 4 M3s
thermgov: level 2 -> 3 (soc; BIG 80.1 C, battery 33.0 C): M3s <= 962 MHz, A55s <= 1456 MHz, GPU <= 455 MHz, 4 M3s
STARLTE GPU: the G3D at 71.3 C: 455000 kHz at most now (thermgov) (sent; the clock reads ... kHz)
thermgov: level 3 -> 2 (soc; BIG 74.6 C, battery 33.0 C): M3s <= 1261 MHz, A55s <= 1690 MHz, GPU not capped, 4 M3s
thermgov: level 1 -> 3 (failsafe; SoC - C, battery 31.0 C, no SoC reading used): ...
cpufreq_gov: thermgov: NO STEP FROM THE TMU DRIVER FOR 5 s: its fail-safe: level 3, the M3s at most 962000 kHz, ...
```

## Cost

- **The GPU cap** at level 3 and above is the one that shows. Measured (board #128) with the GPU at 572 to 455 MHz:
  swaps 33.5 to 31.7/s, swipe 28.5 to 26.8 fps, Settings scroll about 22 to 18.9. That is about 6–15% while it holds.
- **The CPU caps at levels 1–2** did not move swipe fps in the same runs. They slow bursts such as the first boot's
  compile queue, app launches and the AOT work.
- A phone that settled at 82–86 C should now settle in the high 70s, around level 2–3.

The default, `thermgov=2`, only watches: every line above is said (with "(thermgov=2: said only, nothing capped)"), the
sysctls show the level, and nothing is capped, the GPU and the fail-safe included. `thermgov=1` applies the caps;
`thermgov=0` turns the governor off.
