#!/usr/bin/env python3
"""Host tests for the metadata-only IPSW profile inspector (synthetic ZIPs only)."""
import os
import plistlib
import tempfile
import warnings
import zipfile
from importlib.machinery import SourceFileLoader

HERE = os.path.dirname(os.path.abspath(__file__))
INSPECT = SourceFileLoader("ipsw_inspect", os.path.join(HERE, "ipsw-inspect.py")).load_module()

MEMBERS = {
    "BuildManifest.plist": plistlib.dumps({
        "ProductVersion": "16.5", "ProductBuildVersion": "20F66",
        "SupportedProductTypes": ["iPhone10,3", "iPhone10,6"],
    }),
    "Restore.plist": plistlib.dumps({"ProductVersion": "16.5", "ProductBuildVersion": "20F66"}),
    "096-04088-077.dmg": b"rootfs",
    "096-04666-078.dmg": b"cryptex",
    "096-03536-083.dmg": b"app-cryptex",
    "Firmware/all_flash/DeviceTree.d22ap.im4p": b"device-tree",
}


def make_archive(path, members=None):
    with zipfile.ZipFile(path, "w", allowZip64=True) as archive:
        for name, data in (MEMBERS if members is None else members).items():
            archive.writestr(name, data, compress_type=zipfile.ZIP_STORED)
    return os.path.getsize(path)


def run():
    passed = 0

    def check(name, condition):
        nonlocal passed
        if not condition:
            raise SystemExit("FAIL " + name)
        passed += 1
        print("ok   " + name)

    with tempfile.TemporaryDirectory(prefix="scion-ipsw-test-") as work:
        path = os.path.join(work, "synthetic.ipsw")
        size = make_archive(path)
        report = INSPECT.inspect_ipsw(path, expected_size=size)
        check("valid 20F66 archive and required payload members are accepted",
              report["compatible"] and report["build"] == "20F66")
        try:
            INSPECT.inspect_ipsw(path, expected_size=size + 1)
            accepted = True
        except INSPECT.IPSWError:
            accepted = False
        check("wrong archive size is refused", not accepted)

        wrong_build = dict(MEMBERS)
        wrong_build["Restore.plist"] = plistlib.dumps({
            "ProductVersion": "16.5", "ProductBuildVersion": "20F67"
        })
        size = make_archive(path, wrong_build)
        try:
            INSPECT.inspect_ipsw(path, expected_size=size)
            accepted = True
        except INSPECT.IPSWError:
            accepted = False
        check("wrong build number is refused", not accepted)

        missing = dict(MEMBERS)
        del missing["096-04666-078.dmg"]
        size = make_archive(path, missing)
        try:
            INSPECT.inspect_ipsw(path, expected_size=size)
            accepted = True
        except INSPECT.IPSWError:
            accepted = False
        check("missing OS cryptex is refused", not accepted)

        wrong_products = dict(MEMBERS)
        wrong_products["BuildManifest.plist"] = plistlib.dumps({
            "ProductVersion": "16.5", "ProductBuildVersion": "20F66",
            "SupportedProductTypes": ["iPhone10,1"],
        })
        size = make_archive(path, wrong_products)
        try:
            INSPECT.inspect_ipsw(path, expected_size=size)
            accepted = True
        except INSPECT.IPSWError:
            accepted = False
        check("an IPSW for another device family is refused", not accepted)

        with warnings.catch_warnings():
            warnings.simplefilter("ignore", UserWarning)
            with zipfile.ZipFile(path, "a") as archive:
                archive.writestr("096-04088-077.dmg", b"duplicate")
        size = os.path.getsize(path)
        try:
            INSPECT.inspect_ipsw(path, expected_size=size)
            accepted = True
        except INSPECT.IPSWError:
            accepted = False
        check("duplicate root filesystem member is refused", not accepted)

        with open(path, "wb") as stream:
            stream.write(b"not a zip")
        size = os.path.getsize(path)
        try:
            INSPECT.inspect_ipsw(path, expected_size=size)
            accepted = True
        except INSPECT.IPSWError:
            accepted = False
        check("a corrupt archive is refused", not accepted)

    print(f"ipsw-inspect-test: {passed} checks passed")


if __name__ == "__main__":
    run()
