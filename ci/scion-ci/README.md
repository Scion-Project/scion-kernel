# scion-ci

A small self-hosted CI for Scion-Project/scion-kernel that does not use GitHub Actions. It runs every `run:` step of
`.github/workflows/check.yml` (job `check`) from the commit under test, and builds the S9 kernel and the Metal
bundle on main. User documentation for the project: `docs/CI.md` in scion-kernel.

Three runners, one code base (`config.json` on each host picks the role):

| host | role | commit status | what |
|---|---|---|---|
| MacBook (`~/scion-ci-runner`) | `full`, launchd, `claims` | `scion-ci/check` | the same steps as the mini; takes any free head while it is awake, on AC power and >= 50 % charged, not paused |
| Mac mini (`~/scion-ci`) | `full`, launchd, `claims` + `standby` | `scion-ci/check` | every check.yml step macOS can run (66 of 71), niced; the Linux-only steps are reported as skipped; runs a head only when the MacBook is away (below) |
| Mac mini | `builds.py`, launchd | `scion-ci/build/kernel-s9-ios27`, `scion-ci/build/kernel-p10-ios27`, `scion-ci/build/metal-bundle`, `scion-ci/build/ksyntax-s9-ios16`, `scion-ci/build/ksyntax-s8-ios16` | main pushes only; last good artefact + SHA256SUMS in `artefacts/<job>/`; waits ("busy") while an agent builds under ~/s9 |
| VPS (`~/scion-ci`) | `linux-only`, systemd | `scion-ci/check-linux` | the steps listed in `linux-only`; status page; published logs |

Two runners of one context share the queue through GitHub's commit statuses (`claims.py`, `claimrun.py`): a runner
that starts a head posts `pending "running check.yml (...) [<runner>]"` and re-posts it every 3 min; a claim is fresh
for 12 min; a head with a result is never run again; with two fresh claims the earlier one wins. The MacBook takes any
free head (polls every 60 s). The mini (`standby`) takes a head only when the MacBook holds no fresh claim and the head
has waited 6 min unclaimed. A MacBook that sleeps or goes offline mid-run lets its claim go stale and the mini runs the
head again; back awake it sees the mini's claim and drops its own run without posting. On battery, below 50 %, below
2 GiB free during a run or with `~/scion-ci-runner/PAUSE` present it gives the head back at once
(`pending "released [macbook]: <why>"`). Only the mini posts "queued" (`announce`). A pull request run on the MacBook
is judged against the MacBook's own runs of main (the mini's runs are not on that host).

Each Mac publishes each run directory to the VPS with rsync over ssh (a key restricted on the VPS to
`rrsync -wo ~/private/scion-ci/runs`). The VPS builds the status page from all runs.

This directory is the runner's source. Each host runs a copy in `~/scion-ci` (code files only: `config.json`,
`secrets/` and the state directories stay on the host). Deploy after a merge:

    # VPS
    cp ci/scion-ci/{scion_ci.py,announce.py,claims.py,claimrun.py,diskuse.py,workflow.py,verdict.py,run_pages.py,builds.py,status_page.py,features.yml,known-failures,linux-only} ~/scion-ci/
    systemctl --user restart scion-ci
    # mini (the same files; then restart both agents)
    launchctl kickstart -k gui/$(id -u)/ie.scion-ci.poll; launchctl kickstart -k gui/$(id -u)/ie.scion-ci.builds
    # MacBook (the same files into ~/scion-ci-runner; shim/ too)
    launchctl kickstart -k gui/$(id -u)/ie.scion-ci.runner

First install: copy `config.mini.json` or `config.vps.json` to `~/scion-ci/config.json` (on the MacBook
`config.macbook.json` to `~/scion-ci-runner/config.json`) (fill `publish_rsync`), the
plists with `__HOME__` replaced by the home directory into `~/Library/LaunchAgents/`, or `scion-ci.service` into
`~/.config/systemd/user/`.

Files (code; no secrets):

| file | what |
|---|---|
| `scion_ci.py` | runner, poller, GitHub statuses, run pages, rotation (`poll`, `run`, `page`, `rotate`, `builds`) |
| `announce.py` | the "queued" / "not tested" statuses, beside the poll loop |
| `merge_approved.py` | `/merge` by the author of an approved pull request (CONTRIBUTING.md); runs on the VPS, apart from the runner |
| `claims.py` | two runners of one context: a head's statuses read as final / claimed by whom / free; the laptop's power guard (no state) |
| `claimrun.py` | the claim a run holds (heartbeat, take-over, release), and which queued head a runner takes |
| `diskuse.py` | the disk arithmetic |
| `workflow.py` | what the runner reads from the commit and the rule files: check.yml's steps, the rules, what one step gets, the Mesa cache key (no state) |
| `verdict.py` | a run's state and summary from its steps; a pull request against its baseline (no state) |
| `run_pages.py` | the HTML of a run's page and of the list of runs (strings only) |
| `scion-ci-test.py` | the runner's test (in `check.yml`): the three files above, the repository's own check.yml and rule files, the run loop and the queue on a throwaway repository, and two runners sharing a context (claims) |
| `builds.py` | the two build jobs (mini) |
| `status_page.py` | the status page (main, open PRs, builds, switches x phone results) |
| `features.yml` | the switches the status page reports and how main's default is read from the repo |
| `known-failures` | steps known to fail on main, with reasons (`<part of step name> :: <reason>`) |
| `linux-only` | steps only the VPS runs, with reasons |
| `host-skips` | steps a host cannot run, with reasons (empty) |
| `shim/sudo` | refuses sudo inside steps |
| `scion-ci.service`, `ie.scion-ci.poll.plist`, `ie.scion-ci.builds.plist`, `ie.scion-ci.runner.plist` (MacBook) | service definitions (`__HOME__` = the home directory) |
| `config.mini.json`, `config.vps.json`, `config.macbook.json` | each host's `config.json` (`publish_rsync` filled in on the host) |

State (not code): `repo/` (bare blob-less mirror), `work/` (the one worktree), `cache/mesa-<key>`, `home/`, `tmp/`,
`state/`; on the mini also `venv/`, `builds/` (build worktree + metal27 work dir), `artefacts/`, `published/`, and
`secrets/` (mode 700: `gh-token` mode 600, the rsync key).

Operate, VPS:

    systemctl --user status|start|stop|restart scion-ci     # XDG_RUNTIME_DIR=/run/user/$(id -u) in a non-login shell
    tail -f ~/scion-ci/state/poller.out
    python3 ~/scion-ci/scion_ci.py page

Operate, mini:

    launchctl kickstart -k gui/$(id -u)/ie.scion-ci.poll     # restart (also .builds)
    launchctl bootout gui/$(id -u)/ie.scion-ci.poll           # stop
    launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/ie.scion-ci.poll.plist   # start
    tail -f ~/scion-ci/state/poller.out ~/scion-ci/state/builds.out
    ~/scion-ci/venv/bin/python ~/scion-ci/scion_ci.py run <sha|branch> [--pr N] [--ref NAME] [--no-post]
    ~/scion-ci/venv/bin/python ~/scion-ci/scion_ci.py rejudge <run-id>     # judge a finished run again and re-post

Operate, MacBook: pause `touch ~/scion-ci-runner/PAUSE` (a running head is given back within ~10 s), resume
`rm ~/scion-ci-runner/PAUSE`, log `tail ~/scion-ci-runner/state/poller.out`. Remove:
`launchctl bootout gui/$(id -u)/ie.scion-ci.runner; rm -f ~/Library/LaunchAgents/ie.scion-ci.runner.plist; rm -rf ~/scion-ci-runner`.
It runs at nice 10 with `make -j6`, keeps the Mac from idle sleep (`caffeinate -i`, on AC) only while a run is going,
refuses a run under 6 GiB free or above 5 GiB used, and keeps 10 runs.

Limits: one run at a time per host (`state/run.lock`). The VPS refuses a run under 1.5 GiB free or above 1.5 GiB
used (`min_free_gb`, `cap_gb`); the mini refuses a check run under 4.5 GiB free (`min_free_gb`: a run needs well
under 1 GiB, and the phone agents need ~3.5 GiB for a root pull), a build under 6 GiB (`build_min_free_gb`: the
kernel build), and anything above 10 GiB used. A refusal posts `error` once per commit (GitHub keeps at most 1000
statuses per commit and context), writes `state/ALERT`, and is retried at the next pass. Runs kept: 120 on
the VPS, 30 on the mini (newest 10 plain, older gzipped). Git calls ignore `~/.gitconfig`, which other agents share.
