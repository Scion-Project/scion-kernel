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
UFS_SOURCE = ROOT / "drivers" / "storage" / "ufs" / "host" / "hakios.ufshc.c"
UFS_POLICY = ROOT / "drivers" / "storage" / "ufs" / "host" / "hakios.ufshc_upiu.h"
UFS_DIR = ROOT / "drivers" / "storage" / "ufs"


def ufs_text(prefix):
    """the driver's files of one layer read as one text (hakios.ufshc_*.c the controller, hakios.ufs_*.c the block side)"""
    files = sorted(p for p in UFS_DIR.rglob(prefix + "*.c") if prefix != "hakios.ufs" or not p.name.startswith("hakios.ufshc"))
    return "\n".join(p.read_text(encoding="utf-8") for p in files)
FILEVOL = ROOT / "drivers" / "storage" / "hakios.filevol.c"
USER_INIT = ROOT / "userland" / "src" / "init.c"
FILEVOL_QEMU_TEST = ROOT / "qemu" / "filevol-write-test.py"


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
        audit(unsafe_config, success=False, contains="HAKIOS_UFS is built in")

        # A storage-writing boot argument must be refused even with a clean config.
        audit(no_storage, "ufs_write=1", success=False, contains='boot argument "ufs_write" asks for storage')

        # The only accepted UFS configuration is the source-enforced read-only route.
        ro_args = "ufs_native=4 ufs_native_soc=lga ufs_native_ro=1 ufs_native_step=1"
        audit(ufs_ro, ro_args, ufs_root=ROOT)

        # The audit must also reject a request that disables the read-only policy.
        audit(ufs_ro, "ufs_native=4 ufs_native_soc=lga ufs_native_ro=0 ufs_native_step=1",
              ufs_root=ROOT, success=False, contains='ufs_native_ro=0')

        # Audit the new exception independently of the pinned device-repository audit:
        # only filevol may request it, and every controller WRITE must fit one extent.
        policy = UFS_POLICY.read_text(encoding="utf-8")
        glue = ufs_text("hakios.ufs")
        filevol = FILEVOL.read_text(encoding="utf-8")
        user_init = USER_INIT.read_text(encoding="utf-8")
        qemu_test = FILEVOL_QEMU_TEST.read_text(encoding="utf-8")
        required = {
            "extent containment check": "hc_filevol_contains(p, lun, lba, blocks)",
            "read-only latch": "p->force_ro || (p->ro && !filevol)",
            "extent-only refusal": "a write outside the file-volume extents",
        }
        for label, snippet in required.items():
            if snippet not in policy:
                raise SystemExit("frankel-audit-test: missing UFS policy %s" % label)
        controller = ufs_text("hakios.ufshc")
        if "return hc_pol.window || hc_pol.filevol_window;" not in controller or \
                "if (!hc_write_unit(&lun)) {" not in controller or \
                "hc_make_scsi(&c, lun, SLOT_CONTROL, sync10, sizeof(sync10), 0);" not in controller:
            raise SystemExit("frankel-audit-test: filevol writes do not flush the selected UFS LUN")
        # The Pixel 10's flash holds its owner's Android: both of its entries have the write guard, and the guard closes
        # the filevol window and the generic one (what it refuses is tools/ufs-guard-test.sh's to check).
        for name in ("lga", "lga-qemu"):
            entry = re.search(r'\{\s*\.name = "%s",.*?\n\t\},' % name, controller, flags=re.S)
            if entry is None or ".guard = &ufs_guard_frankel" not in entry.group(0):
                raise SystemExit("frankel-audit-test: the %s entry has no write guard" % name)
        for opener in ("ufshc_open_window(", "ufshc_open_filevol_window("):
            body = controller[controller.index("\n" + opener):]
            if "hc_pol.guard != NULL" not in body[:body.index("\n}\n")]:
                raise SystemExit("frankel-audit-test: %s...) opens a window beside the write guard" % opener)
        for snippet in (
                "!ufs_filevol_selected", "!ufs_native_ro_present", "ufs_native_ro_value != 0",
                'strcmp(soc, "lga") != 0', 'strcmp(soc, "lga-qemu") != 0',
                "ufshc_open_filevol_window(ufs_lun[part], ranges, count)",
                "ufshc_sync() != 0",
                "memcmp(back, src, (size_t)len) != 0",
                "ufs_filevol_write_ready = false",
                "ufshc_force_ro();",
                "ufs_native_write=%s refused with system_apfs=filevol"):
            if snippet not in glue:
                raise SystemExit("frankel-audit-test: missing UFS filevol gate %r" % snippet)
        for snippet in (
                'strcmp(selected, "filevol") != 0',
                'PE_parse_boot_argn("ufs_native_ro", &ro, sizeof(ro)) && ro == 0',
                "hakios_ufs_filevol_write_enable(fv_write_ranges, fv_extent_count)",
                "hakios_ufs_filevol_writable()"):
            if snippet not in filevol:
                raise SystemExit("frankel-audit-test: missing filevol device gate %r" % snippet)
        if 'filevol && ro_arg != NULL && strcmp(ro_arg, "0") == 0' not in user_init:
            raise SystemExit("frankel-audit-test: userland does not require the explicit filevol write mode")
        for snippet in (
                'strcmp(soc, "lga-qemu") != 0',
                'PE_parse_boot_argn("filevol_qemu_test"',
                'hakios_ufs_filevol_test_refusal(outside)',
                'error != EPERM'):
            if snippet not in filevol:
                raise SystemExit("frankel-audit-test: missing QEMU-only filevol test gate %r" % snippet)
        if '"ufs_native_ro=0"' not in qemu_test or '"system_apfs=filevol"' not in qemu_test or \
                '"ufs_native_soc=lga-qemu"' not in qemu_test:
            raise SystemExit("frankel-audit-test: QEMU test does not opt into only the synthetic filevol path")
        if "if not start <= i < end" not in qemu_test or "if changed:" not in qemu_test or \
                '"disk_unchanged": changed == 0' not in qemu_test:
            raise SystemExit("frankel-audit-test: QEMU test does not compare all bytes outside the file extent")

        # A source change that removes the LGA driver's read-only declaration must fail too.
        source = UFS_SOURCE.read_text(encoding="utf-8")
        changed, count = re.subn(r'(\{\s*\.name = "lga",.*?\.read_only = )true', r'\1false',
                                 source, count=1, flags=re.S)
        if count != 1:
            raise SystemExit("frankel-audit-test: could not locate the LGA read-only declaration")
        altered_root = temp / "altered-source"
        altered_file = altered_root / "drivers" / "storage" / "ufs" / "host" / "hakios.ufshc.c"
        altered_file.parent.mkdir(parents=True)
        altered_file.write_text(changed, encoding="utf-8")
        audit(ufs_ro, ro_args, ufs_root=altered_root, success=False,
              contains="the lga entry of hakios.ufshc.c is not .read_only = true")

    print("frankel-audit-test: storage-safety cases and filevol write gates passed")


if __name__ == "__main__":
    main()
