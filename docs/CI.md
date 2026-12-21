# Continuous integration (scion-ci)

GitHub Actions has not started a job on this repository since 24 Nov 2026 (runs stay "queued"; dispatch says the
workflow is disabled). Until that changes, the checks run on **scion-ci**, a small self-hosted CI that does not use
GitHub Actions at all: it reads `.github/workflows/check.yml` from the commit under test, runs its steps itself, and
reports through GitHub's commit-status API.

**`.github/workflows/check.yml` is still the one definition of "the checks"** (what each step is for:
[checks.md](checks.md)). Add or change a check there, as before; scion-ci picks it up on the next commit that
carries it. The runner itself (poller, build jobs, status page, its lists of known failures and Linux-only steps) is in
[`ci/scion-ci/`](../ci/scion-ci/README.md); each host runs a copy of it.

## Where it runs

| runner | machine | what | commit status |
|---|---|---|---|
| main runner | a MacBook while it is awake, on AC power and not paused; the Mac mini otherwise | every step of check.yml that works on macOS (all but the Linux-only ones below) | `scion-ci/check` |
| Linux runner | the VPS | only the steps that need Linux (listed below) | `scion-ci/check-linux` |
| build: kernel | the Mac mini | the S9 iOS 27 kernel from main (`OS_PROFILE=ios-27 make kernel`, the pinned fork) | `scion-ci/build/kernel-s9-ios27` |
| build: Pixel 10 kernel | the Mac mini | the Pixel 10's iOS 27 kernel from main (`MACHINE_CONFIG=FRANKEL OS_PROFILE=ios-27 make kernel`), then started in QEMU through the Tensor G5's shim and `xnuloader` to process 1 off QEMU's UFS device (`qemu/frankel-ios27-gate.sh`); says the kernel is whole, not that it runs on a phone | `scion-ci/build/kernel-p10-ios27` |
| build: Metal bundle | the Mac mini | `StarbiteMetal.bundle` with the native driver (build-host, rust, bridge, mk-panvk27, `mk-bundle27.sh`, native driver in by default) | `scion-ci/build/metal-bundle` |
| build: S9 16.5 compile pack | the Mac mini | the S9's ios-16.5 kernel and its compile pack only (low priority: after the others, at most every 6 hours) | `scion-ci/build/ksyntax-s9-ios16` |
| build: S8 16.5 compile pack | the Mac mini | the same for the S8 (dreamlte) | `scion-ci/build/ksyntax-s8-ios16` |

The two Macs share one queue for `scion-ci/check` through the commit statuses themselves: the runner that starts a
head posts `running check.yml (...) [macbook|mini]` and re-posts it every 3 minutes; the mini starts a head only when
the MacBook holds none and the head has waited 6 minutes. A MacBook that sleeps mid-run is taken over by the mini 12
minutes later (the head runs again from the start); `released [macbook]: ...` means it gave the head back (unplugged,
paused) and the mini will take it. See `ci/scion-ci/README.md`.

The builds run on main's new heads only (not on PR heads, for now). Each keeps only its last good artefact with its
sha256 on the mini. A build waits (status `pending`, "waiting: an agent's build is running") rather than compete
with an agent's build on the mini; builds and checks run at low CPU and I/O priority there.

## For agents and contributors: how to use it

1. Push your branch and open the pull request. Do **not** run check.yml's steps by hand as your evidence.
2. Wait for the commit statuses **`scion-ci/check`** and **`scion-ci/check-linux`** on your PR's head commit (the
   checks list on the PR, or
   `gh api repos/Scion-Project/scion-kernel/commits/<sha>/status --jq '.statuses[]|select(.context|startswith("scion-ci/"))|.context+" "+.state+" "+.description'`).
   A run takes 15-20 minutes on the mini (it shares the machine with agents' builds, at low priority) and 1-5 on
   the VPS. The queue is main's newest head first, then PRs, most recently updated first; after each main run one
   PR goes ahead of the next main head, so PRs are not starved while main moves. Expect a wait when many PRs move.
3. **Merge only when both are `success` on the PR's current head.** `pending` means queued ("queued, N ahead", posted within 2 minutes of a push) or running; `failure`
   names the first failing step in its description; `error` means the head was not tested (superseded on main, or the PR's head moved on) or the
   runner refused to run (low disk) - the description says which.
4. If you push again, the old run is cancelled and the new head is tested. A rerun of the same commit:
   `scion_ci.py run <sha> --pr <n>` on the runner (see below), or ask the agent who owns the CI.
5. After a merge, look at main's `scion-ci/build/*` statuses: they say whether main still builds.

The description reads like `66 passed, 0 known, 0 failed, 5 skipped (linux-only) (15m14s)`:
- **passed**: the step's script exited 0;
- **known**: the step failed, and it is in the known-failures list below (it fails on main too, for a reason outside
  the commit);
- **failed**: for main, any other failing step; for a PR, a failing step **that passes on the baseline** (below);
- **also failing on main**: a PR's failing step that fails on the baseline too - shown, but not blocking;
- **skip**: on the mini, the Linux-only steps (run by the VPS instead).

### How a pull request is judged (baseline)

A PR fails only for a step that fails on the PR **and passes on its baseline**. The baseline is the same runner's run
of the PR's merge-base with main when there is one; else its nearest tested ancestor on main; else the earliest
tested main commit after the merge-base (main as it was soonest after the PR branched); else that runner's latest
main run. A PR is never blamed for what main fixed after it branched: rebase to pick the fix up. The run page names the
baseline run and lists the regressions and the pre-existing failures separately. A step that is new in the PR counts
as the PR's own.

## Where the results are

- On GitHub: the commit statuses above on every tested commit (main's heads and every open PR's head). Each status
  links to its run's page.
- Run pages and logs: `https://claudiusthebot.duckdns.org/private/scion-ci/` (the site's basic-auth area; the mini
  pushes its runs there). `runs.html` lists recent runs; each run has a page with every step, its time and its log
  (`steps/NN.txt`; older runs' logs are gzipped); builds have one log (`build.txt`).
- The status page (`index.html` / `STATUS.md` there): main's head and the state of each context, the open PRs and
  their state, the known failures and Linux-only steps, and **what is on and what is tested** - each feature switch,
  its default as main's own files say it now, the PR 477 commit that would flip it, and its phone-test result
  (passed / partial / failed / untested, with the date). The phone results are a hand-maintained YAML in the private
  notes (`notes/scion/phone-results.yml`) until the nightly phone job below exists.

## What it runs, and how

- Every `run:` step of job `check` in `check.yml`, in order, in one clean checkout of the commit
  (`git worktree` from a blob-less mirror, `git clean -xffd` before and after each run), with `bash -eo pipefail`
  as GitHub runs them. A failing step does not stop the run: every step is run and reported.
- Per-step timeout 20 minutes (75 for the three steps that may build the pinned Mesa). Logs are captured whole
  (cut in the middle past 2 MB) and scrubbed of tokens.
- Steps get a minimal environment: no GitHub token, `HOME` an empty scratch directory, no `sudo` (a shim refuses
  it; the packages check.yml would `apt-get install` are already on the VPS). `${{ secrets.* }}` expressions are
  empty. Network is available as the steps need it (the device-repository sync, the Mesa tarball, the XNU fork).
- The pinned Mesa (`tools/ios27/metal/mk-panvk27.sh`'s `MESA_SHA256` and patch list) is built once and cached
  outside the checkout, keyed by a digest of the pin, its patch files, `tools/mesa/air-frontend.patch` and
  `mali-metal/tools/mesa-host.sh`; `MESA_OUT`, `AIR_MESA_SRC` and `AIR_MESA_BUILD` point the three Mesa steps at it
  (so `bifrost-check.sh` runs rather than skipping). A change to the pin builds it again (a few minutes, once).
- `xnu-linux.yml` (the kernel build on Linux, about 2.5 hours and several GB) is **not run**; the Mac mini's
  `scion-ci/build/kernel-s9-ios27` builds the S9 kernel instead.

### Linux-only steps

These pass on Ubuntu and fail on macOS for reasons of the host (found by running every step on both at main
d69ab1d1). The mini skips them; the VPS runs exactly these:

- `The iOS 27 root is grown to fill the S9's USERDATA (hfs-grow.py)`: needs mkfs.hfsplus/fsck.hfsplus (apt hfsprogs); macOS has none
- `mali-metal, the native Metal driver (M0, off by default)`: mesa-host.sh's host Mesa needs xf86drm.h (libdrm) on macOS
- `mali-metal/tables: Metal -> Mali-G72 translation tables`: same host Mesa build (xf86drm.h missing on macOS)
- `The frontend's per-process switch to the native Metal driver (off by default)`: dispatchtest is killed (signal 9) on macOS; passes on Linux
- `AIR shader front end -> NIR (validated) -> Mali-G72 Bifrost v6`: same host Mesa build (xf86drm.h missing on macOS)

### The pollers

Every 2 minutes each runner fetches its mirror; if main's head has no result, it tests it (main always first, newest
head only - intermediate main commits are recorded as "superseded", since many merges land within one run); then
each open PR from this repository whose head has no result, most recently updated first. One run at a time per
runner. Between steps of a PR run, if the PR's head has moved, the run stops and is marked superseded. Pull requests
from forks are not run.

### Known failures

Kept in `known-failures` on both runners, one line each: `<part of the step's name> :: <reason>`. A step leaves the
list only by an edit to that file; when a listed step passes, the run page says the entry is stale.

The list is **empty** since main 0f246bc2 (#544): the two device-sync steps that were on it (configurations,
generated documentation) pass with the device and SoC repositories synced. A step that fails on main now shows as
`failed` on main, and on PRs as `also failing on main` (not counted against the PR).

### Running it by hand

On the Mac mini (launchd agents `ie.scion-ci.poll` and `ie.scion-ci.builds`, code in `~/scion-ci`):

    launchctl kickstart -k gui/$(id -u)/ie.scion-ci.poll       # restart the checks poller (also .builds)
    launchctl bootout gui/$(id -u)/ie.scion-ci.poll            # stop; start again: launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/ie.scion-ci.poll.plist
    tail -f ~/scion-ci/state/poller.out ~/scion-ci/state/builds.out
    ~/scion-ci/venv/bin/python ~/scion-ci/scion_ci.py run <sha|branch> [--pr N] [--no-post]

On the VPS (systemd user service `scion-ci`, code in `~/scion-ci`):

    systemctl --user status|stop|start|restart scion-ci
    tail -f ~/scion-ci/state/poller.out
    python3 ~/scion-ci/scion_ci.py run <sha|branch> [--pr N] [--no-post]
    python3 ~/scion-ci/scion_ci.py page     # regenerate the status page

### Disk

The mini: one mirror, one checks worktree, one build worktree, the Mesa cache, the build caches (Xcode/KDK are read
from ~/s9/stable, never written: `tools/ios27/s9/stable-inputs.sh`) and the last 30 runs; hard cap 10 GiB; it refuses a check run under 4.5 GiB
free and a build under 6 GiB free. The VPS: one mirror, one worktree, one Mesa build and the published runs; hard cap
1.5 GiB; it refuses to run under 1.5 GiB free. A refusal posts `error` with the reason, once per commit, and the commit
is run when there is room again (an alert on the status page for the VPS).

### Requiring the check for merges (owner's decision)

Not enabled. To make GitHub enforce it: Settings -> Branches -> branch protection rule (or ruleset) for `main` ->
"Require status checks to pass before merging" -> add the checks **`scion-ci/check`** and **`scion-ci/check-linux`** (source: any; they are commit
statuses, not Actions check runs). Optionally "Require branches to be up to date before merging" - not recommended
while main moves every few minutes, since every merge would then force a rerun of every open PR.

## Phone in the loop (design only; not built)

A nightly job that tests main on a real Galaxy S9 and feeds the status page. Nothing of this exists yet as a job;
the pieces it would be made from do.

It would run on the Mac mini beside the CI runners (same launchd pattern) and only after `scion-ci/check`,
`scion-ci/check-linux` and `scion-ci/build/kernel-s9-ios27` are `success` on main's head.

**What it does, each night (quiet hours, see rules):**
1. On the Mac mini: take main's head **only if scion-ci/check is success on it**; build the S9 boot image
   (`tools/ios27/s9/make-boot-image.sh`, as the integrator does) and, when root-side files changed, the root; record
   their hashes.
2. Take the phone lock (below). Flash through the verified scripts only - `flash.sh` / `fastflash-root.py` behind
   `s9guard.py`, which write **only BOOT and USERDATA** and read back to verify (the flash-guard host test is the
   proof of that rule) - then boot.
3. Standard captures, on the spare phone only: boot time (to SpringBoard), Wi-Fi joined and Bluetooth up (console
   lines), idle CPU and temperature over 5 minutes, and the four frame-rate gestures (flicks, page flick, Settings
   scroll, app switcher) with the existing frame-pacing capture (`fa.py` / `tg.py`).
4. Append one dated entry per measured item to `notes/scion/phone-results.yml` (`history:` keeps the old ones) and
   a "nightly" row to the status page: image hashes, main SHA, each number against the previous night, regressions
   in red.
5. Leave the phone booted on the owner's root (the known-good image), release the lock.

**Safety rules it needs:**
- Writes only BOOT and USERDATA, only through the verified scripts (never `dd`, never a by-name link without
  s9guard's check). A refusal by the guard ends the night's run.
- Heat rule: stop the run and leave the phone idle (screen off) when the hottest zone passes 80 C or the battery
  passes 42 C; resume only under 50 C; never charge-and-load above 40 C battery.
- Quiet hours: runs only in an agreed window (e.g. 02:00-06:00 local), never when an agent session holds the
  phone, and skips the night when the phone is below 50 % battery.
- One lock: a lock file on the Mac mini (e.g. `~/s9/PHONE.lock` with holder, pid, start time and a TTL) taken by
  the nightly job and by every phone agent's scripts before any fastboot/ADB/console write; stale locks expire after
  the TTL and are reported, never silently stolen.
- A stop switch: a file (`~/s9/NIGHTLY-OFF`) that the job checks before every step.
- Every image it flashes is kept with its hash until the next night, so a bad night can be reproduced.

**What exists to build it from:** the phone agents' scripts on the mini under `~/s9/agents/phone1-*/` (flash,
verify, boot, console capture, the switch/back-out scripts of the native-Metal sessions), the frame-pacing tools
(`fa.py`, `tg.py`, the PACING method in `docs/ios27/PACING.md`), the integrator's image build
(`integrator-*/out/img/` with hashes), and the guarded install tools in this repository (`tools/ios27/s9/flash.sh`,
`tools/ios27/fullroot/fastflash-root.py`, `tools/ios27/fullroot/s9guard.py`).

**What is missing:** a single non-interactive entry point that does build -> flash -> boot -> capture -> back-out
without an agent's judgement; the shared lock file convention (each phone agent uses its own today); a machine-
readable capture output (today's results are prose in session notes); a scheduler on the mini (launchd job) and a
way for its results to reach this host (a push to the notes, or an upload to the status area); and a decision on
which phone is "the spare" and that it is reserved for the job at night.
