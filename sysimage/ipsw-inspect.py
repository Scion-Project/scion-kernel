#!/usr/bin/env python3
"""Inspect the one IPSW profile currently consumed by Scion's iOS 16.5 image recipe.

Metadata-only preflight: never extracts, modifies, downloads, or stores Apple files.
The IPSW remains a user-supplied input and must not be committed to this repository.

usage: python3 sysimage/ipsw-inspect.py PATH [--json]
"""
from __future__ import annotations

import argparse
import json
import os
import plistlib
import sys
import zipfile

PROFILE = {
    "id": "ios-16.5-20F66-iphone10,3-iphone10,6",
    "product_version": "16.5",
    "build": "20F66",
    "products": ("iPhone10,3", "iPhone10,6"),
    "ipsw_size": 6_165_698_198,
}
REQUIRED_MEMBERS = (
    "BuildManifest.plist",
    "Restore.plist",
    "096-04088-077.dmg",
    "096-04666-078.dmg",
    "096-03536-083.dmg",
    "Firmware/all_flash/DeviceTree.d22ap.im4p",
)
MAX_PLIST_SIZE = 32 * 1024 * 1024


class IPSWError(ValueError):
    """The selected archive is not a complete match for a supported IPSW profile."""


def _read_plist(archive: zipfile.ZipFile, name: str) -> dict:
    info = archive.getinfo(name)
    if info.file_size <= 0 or info.file_size > MAX_PLIST_SIZE:
        raise IPSWError(f"{name}: unexpected plist size ({info.file_size} bytes)")
    if info.flag_bits & 0x1:
        raise IPSWError(f"{name}: encrypted ZIP members are not supported")
    try:
        value = plistlib.loads(archive.read(info))
    except (plistlib.InvalidFileException, OSError, ValueError) as error:
        raise IPSWError(f"{name}: invalid property list: {error}") from error
    if not isinstance(value, dict):
        raise IPSWError(f"{name}: property-list root is not a dictionary")
    return value


def _metadata(documents: list[dict]) -> tuple[str, str, set[str]]:
    versions: set[str] = set()
    builds: set[str] = set()
    products: set[str] = set()
    for document in documents:
        version = document.get("ProductVersion")
        build = document.get("ProductBuildVersion")
        if isinstance(version, str) and version:
            versions.add(version)
        if isinstance(build, str) and build:
            builds.add(build)
        supported = document.get("SupportedProductTypes", ())
        if isinstance(supported, (list, tuple)):
            products.update(item for item in supported if isinstance(item, str))
        identities = document.get("BuildIdentities", ())
        if isinstance(identities, (list, tuple)):
            for identity in identities:
                if not isinstance(identity, dict):
                    continue
                info = identity.get("Info", {})
                if isinstance(info, dict):
                    product = info.get("ProductType")
                    if isinstance(product, str):
                        products.add(product)
    if len(versions) != 1:
        raise IPSWError("Restore.plist / BuildManifest.plist do not agree on one ProductVersion")
    if len(builds) != 1:
        raise IPSWError("Restore.plist / BuildManifest.plist do not agree on one ProductBuildVersion")
    return next(iter(versions)), next(iter(builds)), products


def inspect_ipsw(path: str, *, expected_size: int | None = None) -> dict:
    """Return a JSON-safe profile report, failing closed on an unknown or incomplete IPSW."""
    try:
        actual_size = os.path.getsize(path)
    except OSError as error:
        raise IPSWError(f"{path}: {error}") from error
    required_size = PROFILE["ipsw_size"] if expected_size is None else expected_size
    if actual_size != required_size:
        raise IPSWError(
            f"archive is {actual_size} bytes; supported profile requires {required_size} bytes"
        )

    try:
        archive = zipfile.ZipFile(path, "r", allowZip64=True)
    except (OSError, zipfile.BadZipFile, zipfile.LargeZipFile) as error:
        raise IPSWError(f"{path}: not a readable ZIP64 IPSW: {error}") from error

    with archive:
        counts: dict[str, int] = {}
        for info in archive.infolist():
            counts[info.filename] = counts.get(info.filename, 0) + 1
        invalid = [name for name in REQUIRED_MEMBERS if counts.get(name, 0) != 1]
        if invalid:
            raise IPSWError("required members missing or duplicated: " + ", ".join(invalid))

        member_sizes = {}
        for name in REQUIRED_MEMBERS:
            info = archive.getinfo(name)
            if info.file_size <= 0:
                raise IPSWError(f"{name}: empty member")
            if info.flag_bits & 0x1:
                raise IPSWError(f"{name}: encrypted ZIP members are not supported")
            member_sizes[name] = info.file_size

        manifest = _read_plist(archive, "BuildManifest.plist")
        restore = _read_plist(archive, "Restore.plist")
        version, build, products = _metadata([manifest, restore])

    if version != PROFILE["product_version"]:
        raise IPSWError(f"unsupported iOS version {version}; expected {PROFILE['product_version']}")
    if build != PROFILE["build"]:
        raise IPSWError(f"unsupported build {build}; expected {PROFILE['build']}")
    missing_products = sorted(set(PROFILE["products"]) - products)
    if missing_products:
        raise IPSWError("IPSW does not declare supported product types: " + ", ".join(missing_products))

    return {
        "format": 1,
        "profile": PROFILE["id"],
        "product_version": version,
        "build": build,
        "supported_product_types": sorted(products),
        "ipsw_bytes": actual_size,
        "members": member_sizes,
        "compatible": True,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ipsw", help="user-supplied IPSW path")
    parser.add_argument("--json", action="store_true", help="print a machine-readable JSON report")
    args = parser.parse_args()
    try:
        report = inspect_ipsw(args.ipsw)
    except IPSWError as error:
        if args.json:
            print(json.dumps({"compatible": False, "error": str(error)}, sort_keys=True))
        else:
            print(f"ipsw-inspect: {error}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(report, sort_keys=True))
    else:
        print(f"Supported IPSW: {report['profile']}")
        print(f"iOS {report['product_version']} ({report['build']})")
        print(f"Archive: {report['ipsw_bytes']} bytes")
        for name, size in report["members"].items():
            print(f"{size:>12}  {name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
