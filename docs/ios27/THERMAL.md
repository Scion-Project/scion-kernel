# The Galaxy S9's thermal governor under iOS 27 (9 December 2026; built and host-tested, NOT run on a phone)

Scion's iOS 27 kernel already cooled the Exynos 9810 in three separate places. This page explains what each did and what
was missing. It then describes the governor added on top of them (`thermgov=`; `thermgov=1`, which applies the caps, is the kernel's default since 10 Dec (xnu#85, with the tuned release of #536; the tuned release has been replayed on phone 1's readings, not yet run on a phone; `thermgov=0` turns it off); `thermgov=2` steps and says its levels but caps nothing) and the reasons for its
numbers. It also lists its boot arguments, sysctls and log lines, and what it costs.

The rule is the plain C header [`drivers/power/exynos/thermal/hakios.thermal_gov.h`](../../drivers/power/exynos/thermal/hakios.thermal_gov.h),
which `profiles/ios-27.copy` copies to `bsd/sys/`. It is tested on the host by
[`tools/thermal_gov_test.c`](../../tools/thermal_gov_test.c) (`sh tools/thermal-gov-test.sh`, a step of `check.yml`). The
parts that any phone can use, the ladder of levels and the test of a reading, are in `drivers/power/thermal` and shared with the
[Pixel 10](../pixel10-thermal.md); the test holds the S9's results to what they were before. The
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
| 1 | 78 C | 44.0 C | 1586 MHz | — | — | — |
| 2 | 83 C | 46.0 C | 1261 MHz | 1690 MHz | — | — |
| 3 | 88 C | 48.0 C | 962 MHz | 1456 MHz | 455 MHz | — |
| 4 | 92 C | 50.0 C | 650 MHz | 1248 MHz | 455 MHz | — |
| 5 | 95 C | (never) | 650 MHz | 1053 MHz | 260 MHz | only with `thermgov_park=` |

- **Rising is immediate**, and one reading can jump several levels.
- **Falling** is one level at a time, and needs three things: the level has been held `thermgov_hold=` readings (30,
  about 30 s) since it last changed; then `thermgov_dwell=` (10) readings in a row under the trip less `thermgov_hyst=`
  (8 C; 2.0 C for the battery); and the value tested is the higher of the reading and its average (each reading weighs
  1/2^`thermgov_filter=`, 1/4: about 4 s), so a one- or two-second dip between bursts is not cooling. Example: level 1
  (78 C) is left once 30 s have passed and the BIG zone and its average stay under 70 C for 10 s.
- **Why these numbers (10 Dec).** Phone 1 ran `thermgov=1` with the first parameters (5 C, 5 readings, no hold, no
  average; `TGOV_CFG_FIRST` in the header) on 9 Dec (T1): the start burst peaked at 71.8 C instead of 78-80 C and an
  8-minute UI load held at 73.7 C, but the BIG zone swings 55-73 C within 10-30 s under that load, so level 1 was left
  6-26 s after each entry at 57-63 C: 20 level lines in 23 minutes. The CPU governor's 1 s lines give that zone a reading
  a second (the TMU's own poll, `tmu_poll=1000`); `tools/thermal-traces/` holds them and `tools/thermal_gov_test.c`
  replays them through both parameter sets:

  | Trace (phone 1) | Readings | Peak | First: changes (per 23 min) / s capped | Tuned: changes (per 23 min) / s capped |
  |---|---|---|---|---|
  | T1, thermgov=1, 70-95 C | 1355 | 73.7 C | 28 (28.5) / 427 | 4 (4.1) / 650 |
  | T2, thermgov=1, 60-95 C | 1396 | 67.1 C | 35 (34.6) / 720 | 12 (11.9) / 847 |
  | M1P, log only | 928 | 80.3 C | 20 (29.7) / 185 | 15 (22.3) / 423 |
  | CM, log only, Camera through Metal | 337 | 84.0 C | 11 (45.0) / 137 | 9 (36.9) / 221 |

  The entry is unchanged (the first reading over a trip), and the tuned level is at every reading at least the first
  one's, so no cap comes later or leaves sooner: replayed, the peak cannot rise. The price is more time at level 1, which
  cost 0-3 % in flick fps on T1. The replay covers the BIG and LITTLE zones only (the 1 s lines do not carry the G3D and ISP
  zones, which the kernel also takes the hottest of): up to 23:46:36 the T1 replay gives the kernel's own 17 level changes
  to the second; after that the kernel held level 1 on a zone the trace does not have. The log-only traces are open loop
  (nothing was capped), so their counts are what the levels would have been, not what a capped phone would do.
  Not run on a phone yet: phone-tests-1210-followups.md has the test.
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

- caps M3s first from 78 C (the G3D zone's switch-on, five under BIG's control point);
- is at 1261 MHz from 83 C, Samsung's control point;
- caps the GPU from 88 C (the G3D's control point) and reaches the floor (M3s at the 650 MHz `cpucl1` minimum) at 92 C;
- uses Samsung's hotplug-out 96 C as the model for the 95 C emergency;
- keeps Samsung's 455 and 260 MHz GPU steps.

The battery trips are 44.0 C (the recovery point of Samsung's `chg_high_temp`), 46.0 C (`chg_high_temp`), 48.0 C and
50.0 C (`temp_high_threshold`, where Samsung calls the battery overheated). A hot battery alone never parks cores.

**Why these trips (20 Dec).** The first ones were 70/75/80/85/95 C and 40/42/44/46 C. On phone 1 (20 Dec, the 19:32Z
boot, on a charging port as every rig phone is) they held the M3s at half of Samsung's rate for the whole boot, with the
SoC 12–25 C under Samsung's control point:

| When | Reading | Level | M3s ≤ |
|---|---|---|---|
| 2 s after the start | battery 40.9 C, BIG 52.1 C | 1 (battery) | 1586 MHz |
| 71 s | BIG 75.4 C once, battery 41.6 C | 2 (SoC), then held by the battery at 41.6–42.7 C with BIG at 58–71 C | 1261 MHz |
| 13 min | battery 44.0 C, BIG 70.9 C | 3 (battery) | 962 MHz, GPU 455 MHz |

All four M3s were at 100% throughout. Samsung's kernel has no battery trip on the CPU: 41, 42 and 46 C are its charging
bands, and the charger driver here already stops charging at 41.0 C. `tools/thermal_gov_test.c` (`test_now`) replays those
readings: no cap with the new trips, levels 2 and 3 with the old (kept as `TGOV_CFG_TUNED_1210`). The CPU governor's own
cooling from 83 C, the 96 C cut, the fail-safe level and the 110 C stop are unchanged.

## Boot arguments

| Argument | Default | Meaning |
|---|---|---|
| `thermgov=` | `1` (with the 10 Dec xnu PR; `2` before) | 0 off; 1 on (caps); 2 steps and logs, caps nothing |
| `thermgov_trips=` | `78,83,88,92,95` (20 Dec; `70,75,80,85,95` before) | Five SoC trips, C, ascending, 50–105, top under `tmu_stop=` |
| `thermgov_batt=` | `44,46,48,50` (20 Dec; `40,42,44,46` before) | Four battery trips, C (one decimal allowed); `0` ignores the battery |
| `thermgov_hyst=` | `8` | SoC hysteresis, C (1–10) |
| `thermgov_dwell=` | `10` | Readings under the trip before each step down (1–60) |
| `thermgov_hold=` | `30` | Readings a level is held at the least before it may fall (0–600; needs the 10 Dec xnu PR) |
| `thermgov_filter=` | `2` | The release average: each reading weighs 1/2^N (0 none, 1–4; needs the 10 Dec xnu PR) |
| `thermgov_failsafe=` | `3` | Level held without a reading (1–5) |
| `thermgov_park=` | `0` | At level 5: 1 parks two M3s, 2 all four |

A value that does not read or does not hold together is logged and the defaults are used. The governor only runs with
`tmu=` (the TMU driver). The CPU caps need `cpufreq_gov=1`, and the start line warns without it. The battery needs
`sweetchg=1` or `2` (every Scion S9 line has `sweetchg=2`). The first start line said "no battery reading yet" on phone 1
because it is printed before the charger driver's first reading; the level lines 33 s later had the battery (34.4-37.9 C
over T1). With the 10 Dec xnu PR the start line says "NOT read in this boot" only when `sweetchg=` is missing. No battery
trip has fired on a phone (40 C was never reached). The iOS 27 kernel's arguments have no catalogue in `tools/boot-args.py`, which covers the iOS 16.5
fork, so they are listed here, like `ocp_guard=` in [OCP.md](OCP.md).

## Sysctls (read only)

`kern.hakios.thermgov.` `mode`, `level`, `cause` (none, soc, battery, failsafe), `soc_mc`, `battery_dc`, `big_khz`,
`lit_khz`, `gpu_khz` (0: no cap), `m3s`, `changes`, `rejected`, `trips`, `battery_trips`. Also `kern.hakios.thermal_max_mc`.

## Log lines

```
thermgov: on; levels 1-5 from 70,75,80,85,95 C on the hottest zone, 1-4 from 40,42,44,46 C on the battery (from the charger's first reading); up on the reading over a trip; down a level after 10 readings under the trip less 8 C (the higher of the reading and its average, 1/4), 30 readings at the least at a level; fail-safe level 3; parking at level 5: off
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

`thermgov=2` only watches: every line above is said (with "(thermgov=2: said only, nothing capped)"), the
sysctls show the level, and nothing is capped, the GPU and the fail-safe included. `thermgov=1` applies the caps;
`thermgov=0` turns the governor off.
