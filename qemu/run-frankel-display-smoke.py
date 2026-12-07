"""Run a Frankel QEMU boot and capture its CPU-rendered framebuffer."""

import os
from pathlib import Path
import subprocess
import sys
import time

TOP = Path(__file__).resolve().parents[1]


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: python3 qemu/run-frankel-display-smoke.py SECONDS [XNU boot arguments...]", file=sys.stderr)
        return 2

    seconds = int(sys.argv[1])
    out = Path(os.environ.get("OUT", TOP / "out-frankel-display-qemu")).resolve()
    log = Path(os.environ.get("QEMU_LOG", out / "frankel-qemu.log")).resolve()
    monitor = Path(os.environ.get("QEMU_MONITOR", out / "monitor.sock")).resolve()
    screenshot = Path(os.environ.get("FBSHOT_OUT", out / "frankel-qemu-screen.png")).resolve()
    out.mkdir(parents=True, exist_ok=True)
    log.parent.mkdir(parents=True, exist_ok=True)
    screenshot.parent.mkdir(parents=True, exist_ok=True)
    monitor.unlink(missing_ok=True)

    env = os.environ.copy()
    env["QEMU_MONITOR"] = str(monitor)
    command = [
        "bash",
        str(TOP / "socs/lga/shim/qemu-test.sh"),
        str(seconds),
        *sys.argv[2:],
    ]

    with log.open("wb") as output:
        process = subprocess.Popen(command, cwd=TOP, env=env, stdout=output, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 120
            ready = False
            while time.monotonic() < deadline:
                text = log.read_text(errors="replace") if log.exists() else ""
                if ("MiniIOMobileFramebuffer: display 1080x2424" in text and
                        "I am process 1, uid 0" in text):
                    ready = True
                    break
                if process.poll() is not None:
                    break
                time.sleep(1)

            if not ready:
                process.wait(timeout=seconds + 100)
                print("display smoke: framebuffer or PID 1 did not become ready", file=sys.stderr)
                print(log.read_text(errors="replace")[-20000:], file=sys.stderr)
                return 1

            shot_env = env.copy()
            shot_env["FBSHOT_REQUIRE_VISIBLE"] = "1"
            subprocess.run(
                [
                    sys.executable,
                    str(TOP / "qemu/fbshot.py"),
                    str(monitor),
                    str(screenshot),
                    "0x100000000",
                    "1080",
                    "2424",
                    "4320",
                ],
                cwd=TOP,
                env=shot_env,
                check=True,
            )

            process.wait(timeout=seconds + 100)
            text = log.read_text(errors="replace")
            required = (
                "CurrentEL=1",
                "MiniIOMobileFramebuffer: display 1080x2424",
                "MiniIOMobileFramebuffer: CPU surface selftest PASS: red/green pixels verified",
                "Hello from user space on Darwin!",
                "I am process 1, uid 0",
                "kernel returned: log at",
            )
            missing = [marker for marker in required if marker not in text]
            if missing:
                print("display smoke: missing evidence: " + repr(missing), file=sys.stderr)
                print(text[-20000:], file=sys.stderr)
                return 1
            if "Panicked task" in text:
                print("display smoke: guest panicked", file=sys.stderr)
                return 1
            handoff = "recovered from PE_Video" if "recovering PE_Video handoff" in text else "already initialized by early console"
            print("display smoke: framebuffer " + handoff + "; MiniIOMobileFramebuffer active; non-black CPU-rendered screen captured")
            print("display smoke screenshot: " + str(screenshot))
            return 0
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    raise SystemExit(main())
