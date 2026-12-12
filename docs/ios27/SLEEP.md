<!-- SPDX-License-Identifier: MIT-0 -->
# iOS 27 on the Galaxy S9: sleep, idle drain and the daily reset (12 December 2026)

Gap 2 of the feature gaps: the phone never sleeps, nothing measured its drain with the screen off, and the fork's built-in
line carries `sweetreboot=86400`, which resets every boot into TWRP after a day. This page sets out why the reset is
there and what replaces it, what the logs say an idle S9 spends its power on, what real suspend needs, a staged plan,
the stage-1 switches built so far (all **off** by default) and the phone test for each.

Sources: the fork `Scion-Project/xnu` `scion/xnu-12377` at `d796386`; this repository at `8699dc1b`; phone 1's logs of
12 December on the Mac mini (`r6`: X97bdsh image, Home screen idle 02:57-03:09; `r8`: MF4dsh image, the 03:31-03:41
soak); `docs/screen-off-power.md` (the 16.5 line), `CPU-IDLE.md`, `BIG-CORES.md`, `HANG-WATCHDOG.md`. Samsung's kernel was read for
facts only (CPU-IDLE.md cites them); nothing of it is in either repository.

## 1. `sweetreboot=86400`: why it is there, and what removes it

`sweetreboot=N` does three things (`bsd/dev/starlte_reboot.c`, `bsd/dev/herolte_log.c`):

1. the persistent log thread resets into TWRP once `ticks * 10 >= N` (it wakes every 10 s);
2. a timer thread does the same N s after boot when the UFS log is not running (`secs > 1`), 60 s later if the log thread
   is stuck;
3. **it arms `sweet_panic_hook`** (`starlte_reboot_setup()`): a panic writes its log tail into the ramoops pmsg ring
   at 0xFED14000 and resets into recovery through the PMU (INFORM2 0x12345678, INFORM3 0x12345674, SWRESET).

It went into the kernel's own line on 9 November (xnu#3) because test lines that dropped it to fit the loader's 608
bytes left phones that neither the console's `return` nor a panic could bring back. Since xnu#1 the PMU is mapped for
`return` without it; the third effect is the one that still depends on it (and on `sweetwdog=`, which calls the same
setup).

So it is **two things in one switch**: a test-rig safety (an unattended test boot goes back to TWRP) and the only thing
that arms panic-to-TWRP on a user's line. It does not cover a hang: a hang in minute one waits 24 hours. The hang's
way out is `sweetwdog=` (HANG-WATCHDOG.md), built, off, never run on a phone. Side effects of the daily reset: no run has
ever lasted more than 24 h, so nobody knows what a long run does (memory growth, log ring wrap, timers that overflow),
and a user's phone reboots into recovery every day.

What must be true to take it off the built-in line:

| | What | Where | State |
|---|---|---|---|
| a | panic-to-TWRP armed on its own: `sweetpanic=1` | fork `starlte_reboot.c` (PR A1) | built, compile-checked; phone test P1 |
| b | the built-in line says `sweetpanic=1` instead of `sweetreboot=86400` | fork `arm_init.c` (PR A2, class B: the owner's call) | built; after P1 |
| c | test lines keep the daily reset by naming it: `tools/ios27/cmdline/starlte-8core.txt`, `-fast.txt`, `-owner.txt` already carry `sweetreboot=86400`; a test image made another way (the merger's own recipe) must add it, and `sweetwdog=60` (#413) | loader lines | to note in each test recipe |
| d | a soak past 24 h with `sweetpanic=1` and no `sweetreboot` | phone | never done |

## 2. What an idle S9 spends its power on (screen on, Home, phone 1, 12 December)

No log has the screen off: in every iOS 27 log searched, backboardd only ever sent RequestPowerChange(1). "SWEET FB:
display off" never appears; on 23 November phone B logged one `RequestPowerChange(0)` 32 s after boot. The sensor hub
was always told "LCD On_Off 1". The figures below are therefore the screen-on idle floor. They come from the kernel's own
lines, and the drain itself was never measured: the phones are always on USB (CDP), so the gauge's current is the
charger's, not the load's.

| Measure (10-11 min windows) | Value |
|---|---|
| CPU, all cores (STARLTE TOP, 60 samples) | mean 16.5 % of one core (median 15 %): backboardd 5.1 %, kernel_task 5.1 %, SpringBoard 1.0 %, akd 0.4 %, var_sync 0.2 %, networkserviceproxy 0.1 % |
| M3 cluster | 4 online, **1794 MHz in 591 of 591 samples**, load 3-8 %; 44-46 C |
| A55 cluster | 4 online, 455 MHz in 578 of 588 samples |
| Idle states | WFI only, on all eight cores; no core, cluster or system power-down exists in a running image (`sweetc2` never on) |
| Display | 9.95 presents/s at idle (CoreAnimation's 10 Hz), 1.8 ms CPU copy each (A5XELTE FB avg_copy_us 1807); the panel scans at 60 Hz |
| Wi-Fi | polled: 4,444,978 looks in 10,016 s = **444 looks/s**, 0.4 % with anything (18,050); each a BAR0 read with the PCIe link in L0 |
| Touch | I2C poll every 5 ms = 200/s, 0 events in the window |
| Governor | its thread every 40 ms (25/s), about 3 console lines/s |
| Sensor hub | about 1.3 messages/s logged (MG 308, Sensor_Algo 211, ACC 162, Proxi 158, Baro 120, gyro, light in 11 min): every sensor streams |
| LSE emulation on the M3s | 77-849 CAS and 1,137-1,499 LD-op traps per 10 s |
| User space | 69 xpcproxy spawns in 11 min (gpsd crash-looping, 11 restarts), wifid about 85 ioctl sets and 72 CURRENT_NETWORK gets, akd/nsurlsessiond bursts |
| Diagnostics | herolte log written to UFS every 10 s, TOP/VM/TMU lines every 8-60 s, touch summary every 30 s |

### Wake-up and drain sources, ranked (estimated; not measured in mA)

1. **The M3 cluster held at 1794 MHz**, four cores online, in WFI only (`cpufreq_gov_big_min=1794000` on the built-in
   line; the frame boost floors them at 1261 MHz besides). Leakage at the M3s' top voltage is the largest steady cost
   of an idle phone.
2. **No power-down at all**: no c2, CPD, SICD or suspend; every core and both clusters stay powered.
3. **Wi-Fi polled 444-500 times a second**: the thread wakes a core every 2 ms and keeps PCIe out of L1.
4. **Touch polled 200 times a second** over I2C (with the screen off, a finger can do nothing yet).
5. **The display path**: 10 presents/s with a CPU copy each, backboardd's 5 %; with the screen off the panel still
   scans (iOS 27 does not ask for display off, and nothing would act on it).
6. **The governor**: 25 wakes/s and 3 log lines/s.
7. **The sensor hub**: every sensor streaming, never told the LCD is off; plus its debug messages.
8. **LSE traps** on the M3s (thousands per 10 s).
9. **Diagnostics**: the UFS log write every 10 s, the periodic TOP/VM/TMU/touch lines.
10. **User space**: gpsd's crash loop, wifid's polling, akd and nsurlsessiond bursts; homed's balloon after about 20 min.

## 3. What real suspend needs

| Piece | Today | Needed |
|---|---|---|
| IOPMrootDomain | refuses sleep (`gSleepDisabledFlag = 1`; `syssleep=1` gives Apple's path back, screen-off-power.md) | stays refused until everything below exists |
| `SweetCPU::haltCPU`, `initCPU(false)` | panic | the last core's PSCI call and the resume through the reset vector |
| PSCI | CPU_ON, CPU_OFF (m3off, sleep_cores on 16.5), CPU_SUSPEND 0x10000 (sweetc2, QEMU only) | CPU_SUSPEND level 1 0x1000000 (CPD), SICD state id 1, system suspend = exynos-pm mode 8, PSCI index 133, level 3 0x3000000 (CPU-IDLE.md (f)) |
| Timer | the architected timer, not always-on | the MCT as the broadcast timer (SICD powers core 0 down too) |
| Exynos modes | none | AFTR = c2 on all cores; LPA/SICD with the PMU's IDLE_IP reporting from each driver in the `idle-ip` list; the four wake-up mask registers (PMU 0x610, 0x614, 0x618, 0x644) |
| Wake sources | none programmed | power key EINT, USB VBUS (MUIC), the PMIC's RTC alarm, Wi-Fi host-wake GPIO, the modem |
| Drivers: quiesce / resume | PCIe/Wi-Fi has `hakios_exynos_pcie_quiesce`; abox has stop paths; nothing has a resume | UFS (link hibern8 and back), PCIe + brcmfmac (D3 and back), abox/codec, touch, sensor hub, DECON/DSIM (and the panel: `panel_sleep`), GPU, USB/DWC3, MFC, cameras; each with setPowerState or a suspend/resume pair |

The 16.5 line (screen-off-power.md) built `panel_sleep=1`, `sleep_cores=1/2` (cores off with processor_exit, back with
CPU_ON) and the display request's logging, all off, never run on a phone; 16.5's backboardd did send display off (1, 0, 1 at boot).

## 4. The plan

**Stage 1, cheap idle wins (no new power states)**

| # | What | Switch (default off) | State |
|---|---|---|---|
| 1a | the screen's state as iOS asks for it, kept for drivers; `panel_sleep=` reaches the panel again; `sweetdrain=` logs the gauge read-only | `panel_sleep=1`, `sweetdrain=S`, sysctl `kern.hakios.display_test` | fork PR, built |
| 1b | the governor with the screen off: the M3s' floor down to `gov_off_big_min` after `gov_off_after_s`, a longer window, frames boost nothing | `gov_off_big_min=650000 gov_off_ms=200` | fork PR + header here, built |
| 1c | touch polled slower with the screen off and nothing going on | `startouch_off_ms=100` | fork PR, built |
| 1d | the Wi-Fi poll spaced out on a quiet link, back to 2 ms at the first find | `brcmfmac_poll_idle_ms=32` | PR here, built |
| 1e | backboardd's own display-off request: why iOS 27 never sends 0 (the 16.5 line did) | - | to find; until then `display_test` stands in |
| 1f | c2 on the A55s, per CPU-IDLE.md's 8-step phone plan from `sweetc2dry=1` | `sweetc2=` | built (QEMU), phone plan exists |
| 1g | the M3s parked while the screen is off (`m3off`, CPU_OFF) | `m3off=` + a screen-off rule | m3off built; the rule to write |
| 1h | the sensor hub told LCD off, its batching | - | to write |
| 1i | quieter diagnostics while off: the governor's lines, the 10 s UFS log write | - | to write |
| 1j | gpsd's crash loop; wifid's power-save mode | - | to find |
| 1k | the MCT driver (needed by SICD) | - | to write |

**Stage 2, real sleep**: CPD on the M3s, then SICD (MCT + idle-ip reporting), then system suspend with the wake sources
and every driver's quiesce/resume above, then IOPMrootDomain's sleep allowed. Each step behind its own switch, one phone
test at a time, `sweetwdog=` on the test line.

## 5. Phone tests

Every test boots a test line with `sweetreboot=86400 sweetwdog=60` (or `sweetpanic=1` once A1 is in) and `sweetdrain=300`.

### The drain protocol (D)

1. Battery at 70 % or more; the phone at room temperature, face down on a table; Wi-Fi associated; no SIM traffic.
2. Boot on the cable, wait for the Home screen plus 5 min. Check the log for `STARLTE DRAIN: the gauge read every 300 s`.
3. Screen off: the console's `button lock`. Look for `SWEET FB: display off` and `STARLTE DISPLAY: the screen off`. If
   neither comes within 30 s (iOS 27 does not ask), `sysctl kern.hakios.display_test=1`, and note it in the result.
4. Take the cable out. Leave it **4 hours** (2 at the least) without touching it.
5. Put the cable back, `button lock` (the screen should come back), then read the `STARLTE DRAIN:` lines from the
   persistent log (the UFS ring the console is written to every 10 s), as other phone tests read it.
6. From the lines with `cable out`: drop those of the first 10 minutes (the gauge settles); A = the first left, B = the
   last. `mAh = rem_A - rem_B`, `h = (up_B - up_A) / 3600`, **mA = mAh / h**, **%/h = 100 x mAh / (full x h)**.
   Cross-check with RepSOC: `(pct_A - pct_B) / h`. The `over 300 s` lines give the curve.
7. Baseline: the same protocol with none of the stage-1 switches, on the same phone, starting within 10 % of the same
   charge. Two baselines must agree within 10 % before any comparison counts.

Everything read is read-only (RepSOC, VCELL, Current, RepCap, FullCapRep, VBUS); nothing is written to the gauge or the
charger.

### Per PR

| PR | Line adds | Pass | Fail (stop, report) |
|---|---|---|---|
| 1a display state (`panel_sleep=1`) | `panel=1 panel_sleep=1` | 20 cycles of `button lock`: the panel dark (no glow in a dark room), `the panel told (panel_sleep)`; the picture back within 1 s each time, with touch working; D shows lower mA than baseline | picture not back: `panel_sleep=0` is the fallback; any panic |
| 1a `sweetdrain=` alone | `sweetdrain=60` | a line every 60 s with plausible values (3.4-4.4 V, rem <= full); cable in/out seen | the gauge silent or `did not answer` while SweetBattery reads it |
| 1b governor | `gov_off_big_min=650000 gov_off_ms=200` | `cpufreq_gov: the screen off: the M3s' floor 650000 kHz` 10 s after off; the M3s' stat at 650 MHz most of the time; screen on: the floor back in the next window, unlock and scroll normal; D at least 15 % under baseline | a hang or panic at the lower rate; a TMU/OCP line; the floor not back after screen on |
| 1c touch | `startouch_off_ms=100` | `polling every 100 ms (the screen off)` a second after off, `every 5 ms` at screen on; a tap right after screen on lands; no `stuck` releases | touch dead after screen on; ghost touches |
| 1d Wi-Fi | `brcmfmac_poll_idle_ms=32` | `a quiet link is looked at down to every 32 ms`; the end-of-run `looks` count at least 5x lower over the same time; ping from the Mac at 1/s: no loss, round trips under 60 ms; a 50 MB download at the usual speed | Wi-Fi drops or stalls; round trips over 100 ms |
| A1 `sweetpanic=1` (P1) | `sweetpanic=1`, **no** `sweetreboot` | `HEROLTE LOG: sweetpanic=1: ...` at boot; `sysctl debug.panic_test=4` ends in TWRP with `STARBITE: XNU panic` in `/sys/fs/pstore/pmsg-ramoops-0` | the phone stays on the panic screen |
| A2 built-in line | the image with A2, no `sweetreboot` on the line | as P1, and a soak: up 26 h, then `return` | a reset into TWRP at 24 h (the old default still in force) |

The results go to the blackboard (topic `phone-tests`) and here.
