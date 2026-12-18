"""scion-ci's disk arithmetic: what the runner and its published logs use, and whether a job may start."""
import os
import shutil


def du(path):
    total = 0
    for root, dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.lstat(os.path.join(root, f)).st_blocks * 512
            except OSError:
                pass
    return total


def gib(n):
    return f"{n / 1024**3:.2f} GiB"


def report(home, publish):
    """(free bytes on home's disk, bytes used by home and publish)."""
    return shutil.disk_usage(home).free, du(home) + du(publish)


def ok(need, cap, free, used):
    """(ok, why). The numbers in the reason are the ones compared (they were once a fixed "1.5 GB" whatever the
    host's floor was)."""
    if free < need:
        return False, f"host disk low: {gib(free)} free, this job needs {gib(need)}"
    if used > cap:
        return False, f"scion-ci over its cap: uses {gib(used)}, cap {gib(cap)}"
    return True, f"{gib(free)} free, scion-ci uses {used/1024**2:.0f} MiB"
