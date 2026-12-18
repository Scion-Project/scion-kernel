# gate/: the Scion regression gate and the stable channel

Each regression of 13–16 Dec (the cameracaptured bridge crash loop, the lock/unlock hang, the AFBC GPU fault freeze,
the lock fade tearing, the blown-out colours) was tested only against its own bug, then merged ON with everything
else, and nothing checked the whole phone. The gate checks the whole phone, on one image, against the last stable one.

**Rule (COMMON.md, QUEUE.md):** no merge to `main` without a full gate PASS on a phone for the merged state (the
merge train's tree). `gate/merge-ok.sh PR` says MERGE-OK or MERGE-REFUSED. Phones go back to `~/s9/channels/stable`
with `gate/channel/revert.sh p1|p2`.

## Run (Mac mini, mesh device `node-377fff7725a6133e662440ba23399db7`)

```
# 1. stage the candidate (the merged state: BOOT built from the train's tree + its root/bundle)
gate/channel/mkroot.sh BASE-root.img /tmp/new-root.img BUNDLE_DIR [VARLOCAL_DIR]     # if the root changes
#   (it empties BASE's leftover /private/var temp first: root step 99-var-temp, ~7 GB on the Dec 2026 base; CLEAN_VAR_TEMP=0 keeps it)
gate/channel/stage.sh NAME boot.img root.img|none SK_COMMIT XNU_COMMIT "note"       # -> ~/s9/channels/candidate
# 2. take the phone's lock (top line "HELD by scion-gate/<agent> ...": ~/s9/phone2.lock = phone 1, ~/s9/phone-b.lock = phone 2)
# 3. run (background it: launchd one-shot job, never KeepAlive)
gate/gate.sh --phone p1 --channel ~/s9/channels/candidate            # full, ~3.5 h
gate/gate.sh --phone p1 --channel ~/s9/channels/candidate --quick    # ~20-25 min, in-progress checks; never promotes
# 4. on a full PASS
gate/channel/promote.sh ~/s9/channels/runs/<TAG>                      # candidate -> stable (refuses anything else)
```

Output: `~/s9/channels/runs/<TAG>/report.txt` (+ `report.json`, `results/*.json`, `shots/`, marks files).

### The root fills USERDATA

Roots are built as 32 GiB volumes, but an S9's USERDATA is bigger (phone 2: 46921 MiB), and a root written as it is
leaves iOS 32 GiB (phone 2 had 786 MB free). `stage.sh` therefore grows the candidate's `root.img` clone in place
(`channel/fitroot.sh` → `tools/ios27/s9/hfs-grow.py --fit`, what `flash.sh` does) to the smallest `USERDATA_BYTES`
recorded in `phones/*.conf`, less 64 MiB, in whole 64 MiB chunks: USERDATA's last 64 MiB hold the kernel's console log
("herolog") and are never part of the image. The new space is sparse, so the clone costs no disk on the Mac. It is grown
**before** `hashroot.py` hashes it, so the MANIFEST's `root_chunks_sha256` is exactly what `install.sh` writes and verifies
(growing at install time would have changed the image after its identity was recorded). Running it again changes
nothing; `KEEP_SIZE=1 gate/channel/stage.sh ...` stages the root as it is; no recorded size also leaves it as it is.
At install `lib/phonehashes.py` reads the phone's USERDATA size (`blockdev --getsize64` on the device s9guard resolved),
prints it as `USERDATA_BYTES=...` (record it in the phone's conf) and refuses a root that would reach the last 64 MiB
(`TOO-BIG`, before anything is read or written). The first install of a grown root writes the new chunks once (phone 2:
220 chunks past the old 32 GiB, 13.75 GiB of zeros, gzip-small over USB, plus the header and bitmap chunks); after
that only changed chunks are written, as before.

## What it checks

| item | how | fails when |
|---|---|---|
| install | lib/install.sh: one TWRP visit; the root's size against USERDATA (TOO-BIG: it would reach the console-log tail); USERDATA chunks that differ + read-back + whole compare; BOOT via ~/s9/flash.sh (FLASH-VERIFIED); protected partitions + VENDOR hashed before/after | anything not verified, any protected partition changed (PARAM: bootloader-written, reported only) |
| boot | suite/boot.sh: backboardd "this launch is proven", SpringBoard on mali-metal, every Metal client's device line, `/var/local/mtl2-native-refused` | a process on the bridge or marked that is not in allow/native-markers.allow (MapKit.SnapshotService, cameracaptured) |
| cc | suite/cc.sh, right after boot on a **freshly installed root** (shader caches as the root shipped them): suite/walk.sh (Control Centre and each module's expanded view, its pages and edit mode, the brightness slider; Notification Centre; Spotlight; Today view; switcher; jiggle mode; a context menu; Settings and six pages; Safari; Notes; the volume HUD; lock-screen Control Centre, notifications, customise; all in dark and light), then Control Centre opened/closed 20× from Home and 10× from the lock screen, then shots Home / Control Centre / Home. py/analyze.py `stalls` reads mali-metal's 10 s reporters. A watchdog stops the suite (RUN/STOP) on a console silent 25 s or no backboardd frame for 45 s, so a hang is reported, not waited on | HANG. Each 10 s report is put down to the walk's steps it overlaps (py/ccsteps.py). **Control Centre** (its walk steps, the cycles, the shots): backboardd frame (new to commit) > 250 ms, or any render-thread pipeline making ≥ 30 ms (a shader cache miss compiled on the render thread: the ccfreeze-1217 freeze). **The rest of the walk**, held to stable's worst for the same steps (baseline.json `cc_steps`, a fresh stable install on phone 2): a frame or compile worse by > 25 % and > 50 ms, a frame > 250 ms where stable had none, a stall at a step with no baseline. Train 32 changed this from an absolute limit over the whole walk, which failed on what stable already does (Safari's first-launch encode, #776); the absolute maxima are still reported. walk < 60 steps; Control Centre not drawn (edge layout vs Home > 0.6) or Home not back (< 0.6); Control Centre shot black > 0.6 or clipped > 0.3 |
| lock | suite/lock.sh: 50 cycles (dark 3–40 s), kernel lines for dark/lit (fade-off DCS 28/29, or SWEET FB display off/on) | any wake press lost (extra press), not dark at lock, wake → display on > 1 s |
| lockdrift | the same cycles, py/drift.py: a snapshot before cycle 1 and after cycle 50 (Home shot, lock-screen shot, phone clock, `kern.hakios.panel_state` = the panel's 0A/CA/B1/DF/DE/DD read back with nothing sent, taken at level 134) | cN's panel readback differs from c0's (any register, or the hash at the same level) or is not as sent; cN's lock screen or Home differs from c0's in any band (mean ±12, saturation ±0.05, clip +0.04): the owner's "more blown out every lock" (17 Dec). A picture difference across a wallpaper phase is INCONCLUSIVE. Kernels without `kern.hakios.panel_state` FAIL it (MISSING readback) |
| tear | the same cycles: did each lock turn the panel off (DCS 28) before the black frame? | any lock blanked by the CPU pixel fade (the bands) |
| fps | suite/fps.sh = fa.sh's 4 rounds × 3 (flicks, Settings scroll, open/close, switcher), FBT ring, py/fa.py | pooled fps below baseline by > max(1.0, 2×run spread), or > 33.3 ms share up by > max(1.5, 2×spread) points |
| faultleg | suite/faultleg.sh, 20 min (quick 10): Today view and back, page 2 and back every ~10 s — the workload that gave thousands of AFBC fault lines an hour before sk #756 (gpufault-1215 flickS.sh) | any as_fault, failed chain or command buffer, marker, crash loop |
| stress | suite/stress.sh, 2 h: Home ↔ Today view ↔ page 2 flicks, Settings open/close, switcher, Settings → Wallpaper carousel | any as_fault, failed GPU chain, failed command buffer, process marked; a crash loop (≥3 crash exits); a process outside allow/exits.allow killed ≥ 2 times; cut short |
| idle | suite/idle.sh, 30 min locked and dark, one wake press | a sensor power-up (FIRST FRAME), a cameracaptured exit, a sleep attempt, ReportMemoryException, an extra press |
| heat | suite/heat.sh, whole run | ≥ 80 °C for 20 s or ≥ 86 °C once (everything stops), or a peak > 78 °C |
| crash | py/analyze.py crashsigs over the whole boot: name + signal + pc − slide; crashtimes: when each happened | a signature not in the baseline nor allow/crash-known.txt. A signature in baseline.json `crash_scoped` (one stable shows only at one place) passes only inside its scope and at most its max per run: the WebKit WebContent null-pc crash within 60 s of the cc walk's Safari step, ≤ 2 (#782); securityd's SIGBUS within 300 s of the console log's start, ≤ 1 (#783). Added in train 32 after its gate failed on both; each reproduces on stable |
| panel | suite/panel.sh: the s6e3ha8 boot lines; `kern.hakios.panel_readback` at 255, 128 and 20 (volatile DSI writes; brightness put back) | the MTP read (C8) failed or is absent ('no MTP'), brightness not by gamma and AOR, no gamma row sent, or a level's CA/B1 read back differs from what was sent. Gamma changes the panel, not the framebuffer, so shots cannot see it |
| shots | suite/shots.sh: Home page 1, the lock screen (clock, before a swipe), Settings top; py/img.py vs baseline/refs/PHONE/ | per region (status/top/mid/low/dock): colour mean, saturation, clip (≥250) and black share vs ref; SSIM; absolute: lock top clip ≤ 0.75 and mean ≤ 228 (blown out), Home mid/low black ≤ 0.15 (black widgets) |

Thresholds: `thresholds.json`. Allow-lists: `allow/`. Baseline numbers and known-fail items: `baseline/baseline.json`
(the image that produced them is named there). Reference pictures: `baseline/refs/<phone>/` on the Mac mini only:
pictures of iOS screens never go into git (provenance rule); their sha256 are listed in `baseline/refs/README.md`.

A known-fail item (listed in the baseline) is reported KNOWN-FAIL and does not fail a candidate; a candidate that
passes it shows FIXED, and the baseline is updated when that candidate is promoted.

## Phone rules the gate keeps

Quiet: no sound, vibration or LED; never Camera; never the torch. **The motor is covered**: channel images boot `haptics=2` (make-boot-image.sh without `USER_IMAGE=1`; stage.sh refuses `haptics=1`), and `lib/common.sh` `quiet_motor` stills it at every attach and after every install/revert boot (`kern.hakios.haptics=0`, else `chmod 000 /dev/hakios-haptic; killall audiomxd`; a `QUIET-MOTOR` mark). `GATE_HAPTICS=1` turns that off, only for a haptics leg with the owner present (docs/ios27/HAPTICS.md "Test phones stay silent"). Only BOOT and USERDATA written; VENDOR read
(hashed) only; never EFS/RADIO/RPMB/PARAM. Heat stop 80 °C × 20 s / 86 °C once. One usb shot per 30 s per phone
(a stamp file in the phone's directory). Launchd: one-shot jobs only.

**Quiet hours (lib/quiet-hours.sh).** Samsung's bootloader and TWRP vibrate the phone at every power-on, which nothing
here can turn off, and the phones are in a family home. Between 21:00 and 08:00 Europe/Dublin (`TZ=Europe/Dublin date
+%H`), every gate helper that reboots or flashes a phone (`lib/install.sh`, `channel/revert.sh`, `gate.sh`, whose run
starts with an install or a reboot) refuses with a `QUIET-HOURS` line and exit 10, unless `GATE_OWNER_DRIVING=1`: the
owner, in person. Console-only commands (`x`, `Cs`, shots, `quiet_motor`) are not affected. `GATE_NOW_HOUR` fakes the
hour for the host test only.

**No gesture on the lock screen (the gesture guard, lib/common.sh).** 18 Dec: backboardd restarted by hand left a phone
on the lock screen, and a scripted Home-page swipe (`touch 850 500 150 500 120`) opened the Camera from it. Every
console `touch` (tap or swipe) a suite sends goes through `Cs`, which sends it only when SpringBoard is known to be
unlocked: a shot classified as Home (`screenok NAME`: `py/img.py screen`, the edge layout against this run's Home shot
and the phone's Home refs, >= 0.6), after which the console shows no lock press (from anyone), no display off (auto-lock
included), no backboardd or SpringBoard start, and no gap over `SCREEN_IDLE_S` (120 s) between commands. An app opened
from that Home keeps it. Otherwise `Cs` takes the shot itself: the lock screen (layout >= 0.45 against the phone's lock
refs) is a hard stop (`LOCK-SCREEN-STOP`, exit 7, `RUN/LOCKSCREEN`: every later step of every suite stops, gate.sh
exits 7); any other unproven screen stops that suite (`UNLOCK-UNPROVEN`, exit 8). The guard never unlocks. Lock-screen
work opts in per gesture, by name: `lockgest NAME` sends only `LOCK_GESTURES` (Control Centre pulled down from the
top-right edge; Notification Centre up and down in mid-screen; the customise hold on the poster), each a vertical move
or a hold above y 850 (never a horizontal swipe, the Camera/torch corners or the bottom edge), used by suite/walk.sh's
three lock steps and suite/cc.sh's lock cycles only. No tap inside Control Centre while locked (its torch, camera,
screen-recording and mic tiles are not mapped from reference shots): it is closed with the Home button. lock.sh and idle.sh press buttons only.
Host test: `bash gate/tests/gesture_guard_test.sh`.

## What it cannot check yet
- Shots near a wallpaper phase change: the stock poster follows the phone's clock and the dusk/dawn change times are
  unmeasured, so shots within 45 min of a phase window's edge, or between windows, are INCONCLUSIVE (the run cannot
  PASS; re-shoot inside a window). Pinning a static poster is the open fix (baseline/refs/README.md).
- The panel's own colour mode / gamma (mDNIe, never programmed): usb shots read the framebuffer, not the panel.
- The look of the off ramp itself: a usb shot takes seconds and cannot sample a 0.5 s fade; the tear item is the
  kernel's own account (panel off before any black pixel), not a camera.
- Wake to first *frame* below log-second resolution on images without sweetfb_fadeoff's ms line.
- Sound, haptics, camera, torch, calls/SMS: owner-present only.
- Settings → Wallpaper coordinates (phones/*.conf WP_STEPS/WP_BACK) need one calibration run per phone.

## Host test

`bash gate/tests/gesture_guard_test.sh` (check.yml step): the gesture guard on a fake phone (console = a file, shot = a
made-up picture): no stamp + lock screen -> nothing sent, exit 7, every later step stopped; Home -> sent; an app screen
-> exit 8; Home seen, then `exec backboardd` / `exec SpringBoard` / a display off / two lock presses / an idle gap ->
a new shot (the lock screen: nothing sent); the lock leg's named gestures; the LOCK_GESTURES table checked; no suite
sends `touch` past `Cs`; a `Cs` without the guard is caught.

`bash gate/tests/quiet_motor_test.sh` (check.yml step; scion-ci/check-linux): `quiet_motor` on a fake phone (its dev
shell answers from a made-up state): the sysctl there -> one line; no sysctl and `/dev/hakios-haptic` 0666 -> chmod 000
and killall audiomxd; already 000 or no device -> nothing changed; `GATE_HAPTICS=1` -> nothing sent; the attach once a
boot; install.sh and gate.sh quieting after their boot, before any button; every line within x's 118 characters; the
image switch (`haptics=1` -> `2` unless `USER_IMAGE=1`) and stage.sh's refusal; the quiet hours (21:00-07:59 refused,
08:00-20:59 allowed, `GATE_OWNER_DRIVING=1`; install.sh, revert.sh and gate.sh exit 10 at night with nothing sent,
`quiet_motor` still goes). Broken variant: chmod without killall must FAIL.

`python3 gate/tests/gate_test.py` (check.yml step): the analysers on made-up logs, the picture checks on made-up
pictures, and the verdict on made-up runs; each broken variant (AFBC GPU faults, cameracaptured crash loop, lost wake
press, not dark, fps drop, long frames, new crash, blown-out lock, black widgets, idle sensor power-ups/sleeps, heat
stop, short stress, pixel-fade tear, lock/unlock drift (blown-out lock screen at c50, a panel register or hash that
moved, a readback not as sent or missing), missing suite, an unlisted process killed) must FAIL. On the phone the drift
check's FAIL is shown with `DRIFT_TEST=k` (suite/lock.sh: the colour block mode changed from cycle k on).
