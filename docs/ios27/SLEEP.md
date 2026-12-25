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
| 1e | why iOS 27 never sends display off: SpringBoard waits for a CoreBrightness display-mode transition before it asks CoreAnimation for the display state, and CoreBrightness has no container for the display (`No container for handle Display(id: 1)`), most likely because no `AppleARMBacklight` service exists (section 6) | `backlight=1` | fork PR xnu#130, built; the cause's last link is inferred, one boot settles it; until then `display_test` stands in |
| 1f | c2 on the A55s, per CPU-IDLE.md's 8-step phone plan from `sweetc2dry=1` | `sweetc2=` | built (QEMU); never run on a phone, which is the only thing that blocks it (section 6) |
| 1g | the M3s while nobody uses the phone: the floor lowered when no finger and no frame for 3 s (the built-in `cpufreq_gov_big_min=1794000` equals the four-core ceiling, which is why the cluster sat at 1794 MHz in 591 of 591 samples); cpus 7 and 6 offline while the screen is off | `gov_idle_big_min=650000`, `gov_off_park=1` (+ `m3off=2 processor_exit=1`) | xnu#127 + header and test here (#638), built |
| 1h | the sensor hub told the screen is off with its own messages (SLEEP 0xD2 / WAKEUP 0xD1), and its sensors read slower meanwhile | `shub_lcd=1` (told only), `shub_lcd=2` (+ `shub_off_ms`, `shub_off_keep`) | #641 + xnu#128, built |
| 1i | quieter diagnostics while off: the UFS ring written every S seconds (and when a quarter of it waits), the governor's lines every S seconds | `herolog_off_s=60`, `gov_off_log=30` | xnu#129 + header and test here (#642), built |
| 1j | gpsd relaunched every 60 s; wifid's refused requests every 10 s and 30 s | - | found, not fixed (section 6): needs one boot with `sweettracename=gpsd` |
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
4. **OWNER-PRESENT**: take the cable out. Leave it **4 hours** (2 at the least) without touching it. (Steps 4 and 5 need
   a person at the phone; everything else is run from the console. For unattended runs use the proxy P below.)
5. Put the cable back, `button lock` (the screen should come back), then read the `STARLTE DRAIN:` lines from the
   persistent log (the UFS ring the console is written to every 10 s), as other phone tests read it.
6. From the lines with `cable out`: drop those of the first 10 minutes (the gauge settles); A = the first left, B = the
   last. `mAh = rem_A - rem_B`, `h = (up_B - up_A) / 3600`, **mA = mAh / h**, **%/h = 100 x mAh / (full x h)**.
   Cross-check with RepSOC: `(pct_A - pct_B) / h`. The `over 300 s` lines give the curve.
7. Baseline: the same protocol with none of the stage-1 switches, on the same phone, starting within 10 % of the same
   charge. Two baselines must agree within 10 % before any comparison counts.

Everything read is read-only (RepSOC, VCELL, Current, RepCap, FullCapRep, VBUS); nothing is written to the gauge or the
charger.

### The cable-in proxy (P), for unattended runs

With the cable in, the gauge's current is the charger's, not the phone's, so D cannot be run without a person. P compares
two runs on the same phone and boot image by what the CPUs and the buses did, which is what the stage-1 switches change.
It is a proxy: it ranks runs, it does not give mA.

1. Boot as for D (`startop=1 shub_say=10` added). Wait for the Home screen plus 5 min.
2. `sysctl kern.hakios.display_test=1` (or `button lock` once 1e passes). Leave it **30 min** untouched.
3. `sysctl kern.hakios.display_test=2`, then read the console log of those 30 min and fill the table:

| Figure | From | What it says |
|---|---|---|
| M3 residency | `cpufreq_gov: stat N s: ... big ms a b c d e`: the ms at each rate bucket, summed over the run | the share of time at 1794 MHz against the low rates |
| M3 load | the same line's `sum big N%` | work left on the big cores |
| M3s online | `cpufreq_gov: m3off ...` line and `sysctl kern.hakios.m3off_stats`: ms at two cores, times offline and back | how long two M3s were parked |
| A55 residency and load | `lit ms a b`, `sum lit N%` | the little cluster |
| core idle states | `sysctl kern.hakios.c2.stats` (with `sweetc2=`): power-downs and time asleep per core | deep idle reached |
| UFS writes | `HEROLTE LOG: ... (N writes left out so far)`; 180 ticks in 30 min | storage wake-ups avoided |
| console lines | lines per minute in the log | diagnostics load |
| sensor frames | `shub_say`'s tally per 10 s | hub traffic |
| Wi-Fi looks, touch polls | the drivers' own end-of-run counts (1c, 1d) | bus polling |
| who ran | `STARLTE TOP` per-process CPU | user-space wake-ups (gpsd, wifid, locationd) |

4. One number to rank two runs: **the M3 index** = the sum over rate buckets of `rate (MHz) x M3s online x seconds`,
   divided by `1794 x 4 x run seconds`. Today's idle phone scores 1.00 by construction (four cores at 1794 MHz all the
   time). A switch that helps lowers it; D then says by how many mA.
5. Baseline first, twice (they must agree within 5 %), then one switch at a time.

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
| 1e backlight service (xnu#130) | `backlight=1` | `SWEET BACKLIGHT: ... published`; SpringBoard's log without `No container for handle`; `button lock` -> `SWEET FB: display off` and `the screen off`, again -> on; auto-lock does the same | a black screen that does not come back; SpringBoard restarting: boot without it. Send back every `SWEET BACKLIGHT:` line |
| 1g idle floor (xnu#127) | `gov_idle_big_min=650000` | `nothing in use: the M3s' floor 650000 kHz` 3 s after the last frame, `in use again` at a touch; gesture fps within the round spread of baseline; P's M3 index well under 1.00 with the screen on and still | scrolling visibly worse; the floor not back at a touch |
| 1g parking (xnu#127) | `m3off=2 processor_exit=1 gov_off_park=1` (+ 1b's) | 10 s after off `gov_off_park: cpus 7 and 6 asked offline`; at on `all four M3s asked back` and four online; take 637-691 us, give 249-257 us per core as before; 20 cycles | `m3off: ... STOPPED`; a core not back; a watchdog reset |
| 1h sensor hub (#641, xnu#128) | `shub_lcd=1 shub_say=10` | `shub: the screen off: SLEEP taken` 2 s after off, `WAKEUP taken` within 100 ms of on; the tally before/after says whether the hub slows by itself; a quick off/on sends nothing; `shub_lcd=2` slows all but proximity | `NOT taken` three times; sensors frozen after WAKEUP |
| 1i diagnostics (#642, xnu#129) | `herolog_off_s=60 gov_off_log=30` | about 10 groups of governor lines in 5 dark minutes (not 300); `a write every 10 s again (N writes left out so far)` at on; the ring read back has no gap | a gap in the ring; `write failed` |
| double tap to wake | `dt2w=1` (the default) | with the screen off two taps turn it on (`a double tap: Home pressed for the screen`), one tap or a swipe does not, and nothing under the fingers is pressed; a tap right after lands | taps wake nothing; the first touch after a wake is lost: `dt2w=0`. No proximity look: a pocket can wake it |

The results go to the blackboard (topic `phone-tests`) and here.

## 6. Stage-1 findings of 12 December (second pass)

**Display off (1e).** Our side is unchanged and works when called: IOMobileFramebuffer selector 12 (0 = off) ->
`SWEET FB: display off` -> `starlte_display_power_set()`. iOS 27 does not call it after boot. Read from the frameworks'
behaviour and SpringBoard's log on phone 1: the lock button reaches SpringBoard; its backlight code asks CoreBrightness
for a display-mode transition (`[Display Mode] Client request transition to display mode 0`); only when that completes
does it ask CoreAnimation for the display state, which is what backboardd turns into selector 12. CoreBrightness
answers `No container for handle Display(id: 1)` from the first second, the transition never completes (watchdogs at
14 s and 18 s; `cbOperationIsOverdue!` at the lock), and no `transitionToDisplayState=off` is ever logged. iOS 16.5's
backboardd blanked directly. CoreBrightness builds the container around a backlight service found in the registry
(property `backlight-control`, class `AppleARMBacklight`); this tree had none. xnu#130 publishes one behind
`backlight=1`, taking nothing and logging what is asked. In the same capture every lock press was followed 26 to 85 ms
later by a wake from the same press; cause not established.

**The M3s at 1794 MHz (1g).** `starlte_default_bootargs` holds `cpufreq_gov_big_min=1794000`; the four-core ceiling is
1794000. The governor does what it is told. Not a load estimate, not a QoS request.

**What blocks `sweetc2` by default (1f).** Nothing in the code that a host can show: it has never run on a phone. Open
on the phone only: whether Samsung's EL3 powers a core down for CPU_SUSPEND from this kernel and re-enters at our entry;
whether an SGI wakes a powered-down core; whether the architected timer survives; the GIC CPU interface's state; the M3s.
The first step costs nothing: `sweetc2dry=1` (prediction only, no power-down), then CPU-IDLE.md's steps 2 to 8.

**gpsd (1j).** Not shown to crash. On phone 1's 3 h 45 min soak gpsd was launched 224 times, 60 or 61 s apart (116 and
104 times; once 64 s). How each ended is not in the log: the kernel's exit lines stop after the first 400 exits, which
are spent 80 s after boot. The 60 s period fits locationd's own cycle with a GNSS daemon that finds no chip (gnssd.md
describes its "gpsd alive" timer and EXIT on the 16.5 line, where Apple's gpsd job is left out and `gnssd` owns the
service). One boot with `sweettracename=gpsd` prints `STARBITE EXIT: gpsd[...] signal S exit E` and settles crash
against orderly exit; the fix then is either to leave Apple's gpsd job out on iOS 27 too, or to give locationd the
honest "no GNSS" answer it stops asking after.

**wifid (1j).** While the request log lasted (it is capped too): a set of request 483 (1 byte) refused every 10 s (210
of 211 intervals), a set of request 481 (0 bytes) refused every 30 s, and CURRENT_NETWORK read about every 6 s. The two
refused requests are not named by our table; naming them (the 802.11 request numbers of this iOS) is the next step, then
answering them so that wifid stops retrying.

## sweetsleep= (system sleep on the S9 line, off by default)

The bits (drivers/power/exynos/suspend/hakios.sweet_suspend_hw.h; the wait loop is osfmk/arm64/sweet_suspend.c in the fork):

| bit | name | what it does |
|---|---|---|
| 0 | S2IDLE | IOPMrootDomain's sleep allowed: the boot CPU waits in WFI, the others parked or off |
| 1, 2 | IDLE_A55, IDLE_M3 | core c2 power-down on cores 1-3, 4-7 |
| 3 | CPD_M3 | M3 cluster power-down (with bit 2) |
| 4 | SEC_CPU_OFF | PSCI CPU_OFF of the other cores while asleep |
| 5 | PSCI_PROBE | read-only PSCI and PMU probe at boot |
| 6 | AUTO_WAKE | wake after [15:8] s (15 s when 0); `kern.hakios.suspend.wake_s` overrides it (1-3600) |
| 7 | WAKE_USB | new USB controller events wake it: a line typed on the USB console, a host attach |

Always armed: the power key (GPA2-4) and Bixby key (GPA0-6) by their pins, the PMIC/RTC line (GPA0-1), and the GIC
lines of the SoC RTC, Wi-Fi host wake, PCIe, the modem and the MCT. Without bit 7 a console command cannot reach a
sleeping phone: the 18 Dec "power key did not wake" run (#825) was a console `button lock`, not a key press.

WDT1 (80 s) keeps running in a sleep: the wait loop feeds it on every turn (xnu, `starlte_hwdog_sleep_feed`), so a loop
that hangs is reset 80 s later. Before that change any sleep over ~80 s ended in a CL1_WDT reset (#825).
