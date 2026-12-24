#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""launchd-daemon.py ROOT PLIST [--undo] : register or remove a LaunchDaemon on an iOS 27 root.

Installs PLIST as /System/Library/LaunchDaemons/<Label>.plist and merges its dictionary
into /System/Library/xpc/launchd.plist under LaunchDaemons (keyed by that path, with
LimitLoadToSessionType = System unless the plist names a session), recording prior state
under /usr/local/share/scion/daemons/<Label>.plist so --undo restores the root
idempotently.

A job keyed under /Library/LaunchDaemons in that cache is not started at boot on the S9
port (20 Dec, phone 2, 27.2: none of the four Apple-services daemons ran); keyed under
/System/Library/LaunchDaemons with LimitLoadToSessionType = System all four ran at boot
(phone 1, 27.3), so the jobs live beside Apple's own. A copy left under /Library/LaunchDaemons by an older run of this
tool (and its /Library key in the cache) is removed on install and on --undo.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import plistlib
import sys


def load_plist(path: Path) -> dict | None:
    if not path.exists():
        return None
    with path.open("rb") as fh:
        return plistlib.load(fh)


def write_plist(path: Path, data: dict, fmt: plistlib.PlistFormat, mode: int = 0o644) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(f".{path.name}.tmp.{os.getpid()}")
    with tmp.open("wb") as fh:
        plistlib.dump(data, fh, fmt=fmt)
    os.chmod(tmp, mode)
    if os.geteuid() == 0:
        os.chown(tmp, 0, 0)
    os.replace(tmp, path)


def prune_empty_dirs(path: Path, stop_at: Path) -> None:
    cur = path
    while cur != stop_at and cur.is_dir():
        try:
            cur.rmdir()
        except OSError:
            break
        cur = cur.parent


DAEMON_DIR = "System/Library/LaunchDaemons"
LEGACY_DIR = "Library/LaunchDaemons"


def job_key(label: str) -> str:
    return f"/{DAEMON_DIR}/{label}.plist"


def drop_legacy(root: Path, jobs: dict, label: str) -> bool:
    """Remove an older /Library/LaunchDaemons install of LABEL; True if the cache changed."""
    legacy = root / LEGACY_DIR / f"{label}.plist"
    if legacy.exists():
        legacy.unlink()
    return jobs.pop(f"/{LEGACY_DIR}/{label}.plist", None) is not None


def take_back(root: Path, key: str) -> None:
    """Drop KEY from launchd-disabled.plist, where fullroot's 20-launchd puts the jobs it switches off.

    On a root that already carries our job, that step can take it for Apple's: its hardware list matches parts of names,
    and "fairplayd" is one of them. Registering the job switches it on, so it must not stay in the list of the others
    (check-root.sh refuses a job in both).
    """
    path = root / "System/Library/xpc/launchd-disabled.plist"
    disabled = load_plist(path)
    if isinstance(disabled, dict) and disabled.pop(key, None) is not None:
        write_plist(path, disabled, plistlib.FMT_BINARY, 0o644)


def install_daemon(root: Path, plist_path: Path) -> None:
    job = load_plist(plist_path)
    if not isinstance(job, dict) or not job.get("Label"):
        raise SystemExit(f"launchd-daemon: {plist_path} has no Label")
    label = str(job["Label"])
    job.setdefault("LimitLoadToSessionType", "System")
    key = job_key(label)
    lp_path = root / "System/Library/xpc/launchd.plist"
    if not lp_path.is_file():
        raise SystemExit(f"launchd-daemon: {lp_path} missing (not an iOS root?)")

    cache = load_plist(lp_path)
    if not isinstance(cache, dict) or not isinstance(cache.get("LaunchDaemons"), dict):
        raise SystemExit(f"launchd-daemon: {lp_path} has no LaunchDaemons dict")

    ov_path = root / "private/var/db/com.apple.xpc.launchd/disabled.plist"
    ov = load_plist(ov_path)

    state_path = root / "usr/local/share/scion/daemons" / f"{label}.plist"
    state = load_plist(state_path)
    if not isinstance(state, dict):
        state = {"label": label, "key": key}
        if key in cache["LaunchDaemons"]:
            state["prev_job"] = cache["LaunchDaemons"][key]
        if isinstance(ov, dict) and label in ov:
            state["prev_override"] = ov[label]
        write_plist(state_path, state, plistlib.FMT_XML, 0o644)
    elif state.get("key") != key:
        # recorded by an older run under /Library/LaunchDaemons: its prev_job belonged to that key
        state.pop("prev_job", None)
        state["key"] = key
        write_plist(state_path, state, plistlib.FMT_XML, 0o644)

    drop_legacy(root, cache["LaunchDaemons"], label)
    daemon_dst = root / DAEMON_DIR / f"{label}.plist"
    write_plist(daemon_dst, job, plistlib.FMT_XML, 0o644)

    cache["LaunchDaemons"][key] = job
    write_plist(lp_path, cache, plistlib.FMT_BINARY, 0o644)
    take_back(root, key)

    if isinstance(ov, dict) and ov.get(label) is True:
        ov.pop(label, None)
        write_plist(ov_path, ov, plistlib.FMT_BINARY, 0o644)

    print(f"launchd-daemon: registered {label} ({key})")


def undo_daemon(root: Path, plist_or_label: str) -> None:
    p = Path(plist_or_label)
    if p.is_file():
        job = load_plist(p)
        if not isinstance(job, dict) or not job.get("Label"):
            raise SystemExit(f"launchd-daemon: {p} has no Label")
        label = str(job["Label"])
    else:
        label = plist_or_label

    key = job_key(label)
    lp_path = root / "System/Library/xpc/launchd.plist"
    ov_path = root / "private/var/db/com.apple.xpc.launchd/disabled.plist"
    state_path = root / "usr/local/share/scion/daemons" / f"{label}.plist"
    daemon_dst = root / DAEMON_DIR / f"{label}.plist"

    state = load_plist(state_path)
    if lp_path.is_file():
        cache = load_plist(lp_path)
        if isinstance(cache, dict) and isinstance(cache.get("LaunchDaemons"), dict):
            jobs = cache["LaunchDaemons"]
            changed = drop_legacy(root, jobs, label)
            if isinstance(state, dict) and "prev_job" in state:
                jobs[key] = state["prev_job"]
                changed = True
            elif key in jobs:
                jobs.pop(key, None)
                changed = True
            if changed:
                write_plist(lp_path, cache, plistlib.FMT_BINARY, 0o644)

    if isinstance(state, dict) and "prev_override" in state and ov_path.is_file():
        ov = load_plist(ov_path)
        if isinstance(ov, dict):
            ov[label] = state["prev_override"]
            write_plist(ov_path, ov, plistlib.FMT_BINARY, 0o644)

    if daemon_dst.exists():
        daemon_dst.unlink()
    legacy = root / LEGACY_DIR / f"{label}.plist"
    if legacy.exists():
        legacy.unlink()
    if state_path.exists():
        state_path.unlink()
        prune_empty_dirs(state_path.parent, root / "usr")
    print(f"launchd-daemon: removed {label}")


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("root", type=Path, help="Mounted iOS root directory")
    ap.add_argument("plist", help="LaunchDaemon plist path (or Label with --undo)")
    ap.add_argument("--undo", action="store_true", help="Remove previously registered daemon")
    args = ap.parse_args(argv)
    if args.undo:
        undo_daemon(args.root, args.plist)
    else:
        install_daemon(args.root, Path(args.plist))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
