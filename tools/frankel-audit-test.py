#!/usr/bin/env python3
"""Exercise the Pixel 10 image audit's fail-closed storage rules on temporary configs."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CONFIG_TOOL = ROOT / "tools" / "hakios-config.py"
AUDIT = ROOT / "devices" / "frankel" / "audit-image.py"
SHIM = ROOT / "socs" / "lga" / "shim"
UFS_SOURCE = ROOT / "drivers" / "storage" / "ufs" / "hakios.ufshc.c"


def run(args, *, success=True, contains=None):
    result = subprocess.run(args, cwd=ROOT, text=True, capture_output=True)
    output = result.stdout + result.stderr
    if (result.returncode == 0) != success:
        raise SystemExit("frankel-audit-test: unexpected exit %d: %s\n%s" %
                         (result.returncode, " ".join(map(str, args)), output))
    if contains and contains not in output:
        raise SystemExit("frankel-audit-test: expected %r in output:\n%s" % (contains, output))
    return output


def make_config(name, path):
    run([sys.executable, str(CONFIG_TOOL), "defconfig", name, "-o", str(path)])


def audit(config, args="", *, ufs_root=None, success=True, contains=None):
    command = [sys.executable, str(AUDIT), "--shim", str(SHIM), "--config", str(config), "--args", args]
    if ufs_root is not None:
        command += ["--ufs-ro", str(ufs_root)]
    return run(command, success=success, contains=contains)


def main():
    if not AUDIT.is_file() or not (SHIM / "audit.py").is_file() or not UFS_SOURCE.is_file():
        raise SystemExit("frankel-audit-test: sync the pinned Frankel and LGA repositories first")

    with tempfile.TemporaryDirectory(prefix="frankel-audit-") as temp:
        temp = Path(temp)
        no_storage = temp / "frankel.config"
        ufs_ro = temp / "frankel-ufs.config"
        make_config("frankel", no_storage)
        make_config("frankel_ufs", ufs_ro)

        # The intended RAM-only image must pass.
        audit(no_storage)

        # Enabling any UFS driver in the RAM-only config must be refused.
        unsafe_config = temp / "unsafe-storage.config"
        unsafe_config.write_text(no_storage.read_text() + "\nCONFIG_HAKIOS_UFS=y\n", encoding="utf-8")
        audit(unsafe_config, success=False, contains="CONFIG_HAKIOS_UFS is built in")

        # A storage-writing boot argument must be refused even with a clean config.
        audit(no_storage, "ufs_write=1", success=False, contains='boot argument "ufs_write" asks for storage')

        # The only accepted UFS configuration is the source-enforced read-only route.
        ro_args = "ufs_native=4 ufs_native_soc=lga ufs_native_ro=1 ufs_native_step=1"
        audit(ufs_ro, ro_args, ufs_root=ROOT)

        # The audit must also reject a request that disables the read-only policy.
        audit(ufs_ro, "ufs_native=4 ufs_native_soc=lga ufs_native_ro=0 ufs_native_step=1",
              ufs_root=ROOT, success=False, contains='ufs_native_ro=0')

        # A source change that removes the LGA driver's read-only declaration must fail too.
        source = UFS_SOURCE.read_text(encoding="utf-8")
        changed, count = re.subn(r'(\\{\\s*\\.name = "lga",.*?\\.read_only = )true', r'\\1false',
                                 source, count=1, flags=re.S)
        if count != 1:
            raise SystemExit("frankel-audit-test: could not locate the LGA read-only declaration")
        altered_root = temp / "altered-source"
        altered_file = altered_root / "drivers" / "storage" / "ufs" / "hakios.ufshc.c"
        altered_file.parent.mkdir(parents=True)
        altered_file.write_text(changed, encoding="utf-8")
        audit(ufs_ro, ro_args, ufs_root=altered_root, success=False,
              contains="the lga entry of hakios.ufshc.c is not .read_only = true")

    print("frankel-audit-test: 6 storage-safety cases passed")


if __name__ == "__main__":
    main()
