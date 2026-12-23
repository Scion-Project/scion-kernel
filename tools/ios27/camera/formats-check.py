#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/ios27/camera/formats-check.py PLIST: the rows of camera_formats.c for one phone against that phone's own
CMCapture.framework/<phone>/AVCaptureSession.plist, on the build machine (the plist is Apple's: it stays there). Each row has to
be the plist's format of that name for every camera the row is offered for, by the rule camera_formats.c gives, or iOS drops the
format. To be run after an update of iOS. Run with python3 -I."""
import pathlib
import plistlib
import re
import sys

CAMERAS = {"BACK": "Back Camera", "FRONT": "Front Camera", "WIDEST": "Back Ultra Wide Camera", "TELE": "Back Telephoto Camera"}


def rows(phone):
    text = (pathlib.Path(__file__).parent / "camera_formats.c").read_text()
    table = re.search(r"stream_format %s\[\] = \{(.*?)\n\};" % phone, text, re.S)
    if table is None:
        sys.exit("formats-check: camera_formats.c has no rows for " + phone)
    for r in re.finditer(r'\{ ([A-Z| ]+), "([^"]+)", (\d+), (\d+), (\d+), (true|false), (\d+) \}', table.group(1)):
        yield r.group(1).split(" | "), r.group(2), [int(r.group(i)) for i in (3, 4, 5)], r.group(6) == "true", int(r.group(7))


def formats(devices, camera):
    device = devices[camera]
    own = device["MultiStream"].get("FigCaptureStreamFormats", {})
    base = device.get("baseCaptureDeviceUniqueName")
    merged = {name: dict(f) for name, f in formats(devices, base).items()} if base else {}
    for name, f in own.items():
        merged.setdefault(name, {}).update(f)
    return merged


def main():
    path = pathlib.Path(sys.argv[1])
    phone = path.parent.name
    devices = {d["uniqueName"]: d for d in plistlib.loads(path.read_bytes())["AVCaptureDevices"] if "MultiStream" in d}
    wrong = checked = 0
    for cameras, name, (width, height, fps), sifr, binning in rows(phone.lower()):
        for camera in cameras:
            f = formats(devices, CAMERAS[camera])
            if name.endswith("'s NonSIFRCompanionFormat"):
                f = f.get(name.split("'")[0], {}).get("NonSIFRCompanionFormat", {})
            else:
                f = f.get(name, {})
            is_ = (f.get("SensorWidth"), f.get("SensorHeight"), f.get("MaxFrameRate", fps), f.get("SIFREnabled", False),
                   f.get("SIFRBinningFactor", 1), f.get("Binned", False), f.get("FES", False), f.get("QuadraBinningFactor", 0))
            checked += 1
            if is_ != (width, height, fps, sifr, binning or 1, False, False, 0):
                wrong += 1
                print(f"formats-check: {phone} {CAMERAS[camera]} {name!r}: the plist has {is_}")
    print(f"formats-check: {phone}: {checked} formats, {wrong} not as the plist has them")
    return wrong != 0 or checked == 0


sys.exit(main())
