# Continuous integration (scion-ci)

GitHub Actions has not started a job on this repository since 24 Nov 2026 (runs stay "queued"; dispatch says the
workflow is disabled). Until that changes, the checks run on **scion-ci**, a small self-hosted runner on the
project's VPS. It does not use GitHub Actions at all: it reads `.github/workflows/check.yml` from the commit under
test, runs its steps itself, and reports through GitHub's commit-status API.

**`.github/workflows/check.yml` is still the one definition of "the checks"** (what each step is for: [checks.md](checks.md)). Add or change a check there, as
before; scion-ci picks it up on the next commit that carries it. Nothing in this repository is specific to scion-ci.

## For agents and contributors: how to use it

1. Push your branch and open the pull request. Do **not** run check.yml's steps by hand as your evidence.
2. Wait for the commit status **`scion-ci/check`** on your PR's head commit (the checks list on the PR, or
   `gh api repos/Scion-Project/scion-kernel/commits/<sha>/status --jq '.statuses[]|select(.context=="scion-ci/check")'`).
   A run takes about 6-10 minutes; the queue is main first, then PRs, newest update first, so expect a wait when
   many PRs move at once.
3. **Merge only when `scion-ci/check` is `success` on the PR's current head.** `pending` means queued or running;
   `failure` names the first failing step in its description; `error` means the run was superseded (your head moved)
   or the CI host refused to run (low disk) - the description says which.
4. If you push again, the old run is cancelled and the new head is tested. A rerun of the same commit is
   `scion_ci.py run <sha> --pr <n>` on the VPS (see below), or ask the agent who owns the CI.

The description reads like `57 passed, 3 known, 0 failed (6m12s)`:
- **passed**: the step's script exited 0;
- **known**: the step failed, and it is in the known-failures list below (it fails on main too, for a reason outside
  the commit);
- **failed**: for main, any other failing step; for a PR, a failing step **that passes on the baseline** (below);
- **also failing on main**: a PR's failing step that fails on the baseline too - shown, but not blocking;
- **skip**: a step the CI host cannot run (none today; listed in `host-skips` on the host with the reason).

### How a pull request is judged (baseline)

A PR fails only for a step that fails on the PR **and passes on its baseline**. The baseline is the scion-ci run of
the PR's merge-base with main when there is one, else main's latest run. The run page names the baseline run and
lists the regressions and the pre-existing failures separately. A step that is new in the PR counts as the PR's own.

## Where the results are

- On GitHub: commit status `scion-ci/check` on every tested commit (main's heads and every open PR's head). The
  status's link opens the run's page.
- Run pages and step logs: `https://claudiusthebot.duckdns.org/private/scion-ci/` (the site's basic-auth area).
  `runs.html` lists the last 50 runs; each run has a page with every step, its time and its log
  (`steps/NN.txt`; older runs' logs are gzipped).
- The status page (`index.html` / `STATUS.md` there): main's head and result, the open PRs and their state, the
  known failures, and **what is on and what is tested** - each feature switch, its default as main's own files say
  it now, the PR 477 commit that would flip it, and its phone-test result (passed / partial / failed / untested,
  with the date). The phone results are a hand-maintained YAML in the private notes (`notes/scion/phone-results.yml`)
  until the nightly phone job below exists.

## What it runs, and how

- Every `run:` step of job `check` in `check.yml`, in order, in one clean checkout of the commit
  (`git worktree` from a blob-less mirror, `git clean -xffd` before each run), with `bash -eo pipefail` as GitHub
  runs them. A failing step does not stop the run: every step is run and reported.
- Per-step timeout 20 minutes (75 for the three steps that may build the pinned Mesa). Logs are captured whole
  (cut in the middle past 2 MB) and scrubbed of tokens.
- Steps get a minimal environment: no GitHub token, `HOME` an empty scratch directory, no `sudo` (a shim refuses it;
  every package check.yml would `apt-get install` is already on the host). `${{ secrets.* }}` expressions are empty.
  Network is available as the steps need it (the device-repository sync, the Mesa tarball).
- The pinned Mesa (`tools/ios27/metal/mk-panvk27.sh`'s `MESA_SHA256` and patch list) is built once and cached
  outside the checkout, keyed by a digest of the pin, its patch files, `tools/mesa/air-frontend.patch` and
  `mali-metal/tools/mesa-host.sh`; `MESA_OUT`, `AIR_MESA_SRC` and `AIR_MESA_BUILD` point the three Mesa steps at it
  (so `bifrost-check.sh` runs rather than skipping). A change to the pin builds it again (about 15 minutes, once).
- `xnu-linux.yml` (the full kernel build, about 2.5 hours and several GB of toolchain and SDKs) is **not run**: the
  VPS has too little disk. It needs a bigger machine (the Mac mini, or a larger VPS) before it can come back.

### The poller

Every 2 minutes: fetch the mirror; if main's head has no result, test it (main always first, newest head only -
intermediate main commits are recorded as "superseded", since many merges land within one run); then each open PR
from this repository whose head has no result, most recently updated first. One run at a time. Between steps of a
PR run, if the PR's head has moved, the run stops and is marked superseded. Pull requests from forks are not run.

### Known failures

Kept in `known-failures` on the CI host, one line each: `<part of the step's name> :: <reason>`. A step leaves the
list only by an edit to that file; when a listed step passes, the run page says the entry is stale. Current list:

- `Configurations - defconfigs, fragments, the arguments made from them`: device-sync: configs/common_defconfig lacks CONFIG_CAM_IDLE_STOP, CAM_S9_FRONT_XFORM, CAM_S9_REAR_XFORM, SB_BAR, STA_REJOIN, WIFI_NOISE once the device repos are synced (fix: tools/hakios-config.py listing common -o configs/common_defconfig)
- `The documentation pages made from the source are current`: device-sync: docs/reference/drivers.md is not what tools/docs-gen.py makes with devices/redwood synced (fix: python3 tools/docs-gen.py after sync)

### Running it by hand (on the VPS)

    systemctl --user status scion-ci        # the poller
    systemctl --user stop scion-ci          # stop / start / restart
    journalctl is not used: the log is ~/scion-ci/state/poller.out
    python3 ~/scion-ci/scion_ci.py run <sha|branch> [--pr N] [--no-post]   # one run now (waits for the poller's run)
    python3 ~/scion-ci/scion_ci.py page     # regenerate the status page

### Disk

The VPS is short of disk. scion-ci keeps one mirror, one worktree, one Mesa build and the last 50 runs (newest 10
with plain logs), and has a hard cap of 1.5 GB for all of it; it refuses to run, posts `error` with the reason and
puts an alert on the status page when the host has under 1.5 GB free.

### Requiring the check for merges (owner's decision)

Not enabled. To make GitHub enforce it: Settings -> Branches -> branch protection rule (or ruleset) for `main` ->
"Require status checks to pass before merging" -> add the check **`scion-ci/check`** (source: any; it is a commit
status, not an Actions check run). Optionally "Require branches to be up to date before merging" - not recommended
while main moves every few minutes, since every merge would then force a rerun of every open PR.

## Phone in the loop (design only; not built)

A nightly job that tests main on a real Galaxy S9 and feeds the status page. Nothing of this exists yet as a job;
the pieces it would be made from do.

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
