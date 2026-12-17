# Reference pictures (kept on the Mac mini only: ~/s9/agents/gate-1216/sk/gate/baseline/refs/<phone>/)

Pictures of iOS screens never go into the repository. Each set is listed here with the image it was taken on.

| phone | file | sha256 (16) | image | taken |
|---|---|---|---|---|
| p1 | home.png (phase day) | 303a484d5bc04981 | S1-H1c-L2-345f2d16 | p1-S1-quick, 16 Dec 20:36Z (12:36 PST on the phone) |
| p1 | lock.png (phase day) | f68d650538da5d34 | S1-H1c-L2-345f2d16 | p1-S1-quick, 16 Dec 20:36Z |
| p1 | settings.png (phase day) | f53d465d8131a996 | S1-H1c-L2-345f2d16 | p1-S1-quick, 16 Dec 20:36Z |
| p1 | night/home.png | 45821d42d3dc722a | stable T30-2a8aace-x151m | p1-abhome-T30, 17 Dec 04:04Z (20:04 PST on the phone) |
| p1 | night/lock.png | 77a7b3b16754efcd | stable T30-2a8aace-x151m | p1-abhome-T30, 17 Dec 04:04Z |
| p1 | night/settings.png | dd2c623a21c38c4a | stable T30-2a8aace-x151m | p1-abhome-T30, 17 Dec 04:04Z |
| p2 | home.png (phase day) | 7315ac09e8ef8d8f | T30-2a8aace-x151m (then candidate, now stable) | p2-T30-full (--make-refs), 16 Dec 22:24Z |
| p2 | lock.png (phase day) | f7ebfb802c72b86b | T30-2a8aace-x151m | p2-T30-full, 16 Dec 22:24Z (carries the blowout: top clip 0.904) |
| p2 | settings.png (phase day) | dd2c623a21c38c4a | T30-2a8aace-x151m | p2-T30-full, 16 Dec 22:24Z |
| p2 | night/home.png | 50dd7bb3205a2eb7 | A2 6ff15ff7 (scion-lockblow-2: T30 + sk #772 + xnu #154) | p2-A2-nightrefs, 17 Dec 09:11Z (01:11 PST on the phone) |
| p2 | night/settings.png | dd2c623a21c38c4a | A2 6ff15ff7 | p2-A2-nightrefs, 17 Dec 09:12Z |
| p2 | night/lock.png | 49380328f29e196e | T31b-8973c68-xbe0f333 (train 31: the blowout fix) | p2-T31b-lockref, 17 Dec 09:42Z (01:41 PST); top clip 0.000, mean 56; ssim 0.794 against A2's lock (10a61ed7, clock 1:11 vs 1:41), A2's top clip 0.000 |

Phases: the stock wallpaper follows the phone's clock (it keeps real local time, PST). On 17 Dec T30, the image the day
set passed, shot at 20:04 PST gave Home ssim 0.839 against the day set (status red 175 vs 223, saturation 0.25 vs 0.14)
and 1.000 against itself; T30b at 19:06 PST matched the night set at 0.996. `py/shotjudge.py` takes the phase from the
phone's clock recorded with the shots (thresholds.json shot_phases: day 09-16 h, night 19-05 h) and judges all three
shots against that set only; the best-matching set is recorded as a diagnostic. When the picture changes between phases
is not measured, so a clock outside every window, or within 45 min of a window edge (shot_phases._guard_min,
`py/phase.py`), leaves the shots INCONCLUSIVE: neither PASS nor FAIL, and the run's verdict cannot be PASS (re-shoot
inside a window). No clock, or no refs for the phase, leaves them MISSING (the run fails). A known fail (shot.lock's
blowout) judged against a non-day set stays KNOWN-FAIL: those refs were shot on the stable image, fail and all. Each
phone needs a set per phase it is run in (MAKE_REFS=1 REF_PHASE=night on the stable image).

Open item: pin a static poster. The active wallpaper on p1 is a MercuryPoster configuration (PosterBoard data store,
`PRBPosterExtensionDataStore/61/Extensions/com.apple.MercuryPoster/configurations/`), whose snapshots re-render with the
time. A static Gradient or Photos poster would make the shots one set at any hour. It has to be made through the phone's
own lock-screen / Settings editor (PosterBoard's gallery has open issues, see #556), never by hand-written PosterKit
files, and it changes the owner's wallpaper: to be done in a daytime session, then both sets re-shot against it.

p2's night Home and Settings come from A2, lockblow-2's test BOOT (stable T30 + the lock fix), not from stable. Phone 2
had no flash to spare on 17 Dec, and taking them from A2 avoided making them on the image they judge. Re-make them from
stable when a flash is spare. p2's night lock ref is made from train 31's image (T31b), the first image that carries the
fix through the gate. p2's day lock ref still carries the blowout: a fixed image's day-phase lock shot will
differ from it (top clip delta, ssim), so re-make it from a fixed image in a day window before a day run on p2. The Settings screen renders byte-identically on both phones and both phases (same sha256).
