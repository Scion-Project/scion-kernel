#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Host tests for tools/ios27/apple-services/launchd-daemon.py."""
from __future__ import annotations

from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

SCRIPT = Path(__file__).resolve().parent / "launchd-daemon.py"


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="scion-launchd-daemon-") as td:
        root = Path(td) / "root"
        (root / "System/Library/xpc").mkdir(parents=True)
        (root / "private/var/db/com.apple.xpc.launchd").mkdir(parents=True)
        lp = root / "System/Library/xpc/launchd.plist"
        ov = root / "private/var/db/com.apple.xpc.launchd/disabled.plist"
        with lp.open("wb") as fh:
            plistlib.dump({"LaunchDaemons": {}}, fh, fmt=plistlib.FMT_BINARY)
        with ov.open("wb") as fh:
            plistlib.dump({"org.scion.testd": True}, fh, fmt=plistlib.FMT_BINARY)

        job_plist = Path(td) / "org.scion.testd.plist"
        job = {
            "Label": "org.scion.testd",
            "ProgramArguments": ["/usr/libexec/testd"],
            "RunAtLoad": True,
            "KeepAlive": True,
        }
        with job_plist.open("wb") as fh:
            plistlib.dump(job, fh, fmt=plistlib.FMT_XML)

        # A copy an older run left under /Library/LaunchDaemons (file and cache key) is moved
        legacy = root / "Library/LaunchDaemons/org.scion.testd.plist"
        legacy.parent.mkdir(parents=True)
        with legacy.open("wb") as fh:
            plistlib.dump(job, fh, fmt=plistlib.FMT_XML)
        with lp.open("wb") as fh:
            plistlib.dump({"LaunchDaemons": {"/Library/LaunchDaemons/org.scion.testd.plist": job}}, fh,
                          fmt=plistlib.FMT_BINARY)

        # 20-launchd switched our job off on a root that already had it; another job there is not ours to touch
        off = root / "System/Library/xpc/launchd-disabled.plist"
        with off.open("wb") as fh:
            plistlib.dump({"/System/Library/LaunchDaemons/org.scion.testd.plist": job, "other": {"Label": "other"}}, fh,
                          fmt=plistlib.FMT_BINARY)

        # Install twice (idempotency check)
        for _ in range(2):
            subprocess.run([sys.executable, str(SCRIPT), str(root), str(job_plist)], check=True)

        want = dict(job, LimitLoadToSessionType="System")
        dst = root / "System/Library/LaunchDaemons/org.scion.testd.plist"
        assert dst.is_file()
        assert plistlib.loads(dst.read_bytes()) == want
        assert not legacy.exists()
        cache = plistlib.loads(lp.read_bytes())
        assert cache["LaunchDaemons"] == {"/System/Library/LaunchDaemons/org.scion.testd.plist": want}
        disabled = plistlib.loads(ov.read_bytes())
        assert "org.scion.testd" not in disabled

        assert plistlib.loads(off.read_bytes()) == {"other": {"Label": "other"}}

        # Undo restores disabled override and removes job
        subprocess.run([sys.executable, str(SCRIPT), str(root), str(job_plist), "--undo"], check=True)
        assert not dst.exists()
        cache = plistlib.loads(lp.read_bytes())
        assert cache["LaunchDaemons"] == {}
        disabled = plistlib.loads(ov.read_bytes())
        assert disabled.get("org.scion.testd") is True

        # Second undo is a no-op
        subprocess.run([sys.executable, str(SCRIPT), str(root), "org.scion.testd", "--undo"], check=True)

    print("launchd-daemon-test: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
