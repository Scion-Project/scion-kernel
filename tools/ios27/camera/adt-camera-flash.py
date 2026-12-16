#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The device-tree property by which iOS 27 offers the flashlight: /product/camera's flash.

    adt-camera-flash.py IN.adt OUT.adt --donor DONOR.adt [--when auto|yes|no] [--line LINE] [--kernel KERNEL]

Why. Control Centre's Flashlight is offered where MobileGestalt answers camera-flash, which comes from the device tree's
/product/camera node's flash property (iOS 16.5's loader put it there with torch=N: xnuloader/loader.c, mkidentity.py).
The S9's iOS 27 tree (tools/ios27/mkadt_starlte.py) takes /product's properties from the donor tree but not its child
nodes, so it has no /product/camera and iOS offers no flashlight (docs/ios27/CONTROL-CENTRE.md: "Flashlight is not shown
at all").

What. A /product/camera node (kept if the tree has one) with the donor's own flash property, copied as it is: nothing
here invents its value, and the donor is the owner's file, never in git. A donor without it leaves the tree unchanged
(and says so).

When (--when auto, make-boot-image.sh's): only if the boot image's command line, with the kernel's built-in arguments it
does not name (tools/ios27/s9/cmdline-inject.py's model), has torch=1, so the kernel makes /dev/hakios-torch
(bsd/dev/starlte_torch.c); otherwise OUT is IN unchanged. --when yes adds it regardless, --when no never.
MobileGestalt may keep an earlier answer in its cache on /var: remove the cache for the answer to be made again.

Unverified until a phone run: that iOS 27's MobileGestalt answers camera-flash from this property. The button then lights
the torch through the camera device's back stream (userland/src/camera_device.c: TorchLevel to /dev/hakios-torch), which
needs cam_s9=7 and cam.dylib in cameracaptured (root step 94-camera): docs/ios27/TORCH.md.
"""
import argparse
import importlib.util
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "herolte"))
import adt  # noqa: E402


def cmdline_inject():
    spec = importlib.util.spec_from_file_location("cmdline_inject", HERE.parent / "s9" / "cmdline-inject.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def torch(line):
    """the value of torch= on the line (the first, as the kernel takes it); 0 if none"""
    for tok in (line or "").replace("\t", " ").split(" "):
        if tok.startswith("torch="):
            m = re.fullmatch(r"torch=(0x[0-9a-fA-F]+|\d+)", tok)
            return int(m.group(1), 0) if m else 0
    return 0


def wanted(args):
    """(add the property?, why)"""
    if args.when == "yes":
        return True, "--when yes"
    if args.when == "no":
        return False, "--when no"
    line = args.line or ""
    if args.kernel:
        ci = cmdline_inject()
        defaults = ci.kernel_defaults(Path(args.kernel).read_bytes())
        if defaults is not None:
            line, _ = ci.merged_line(line, defaults)
    n = torch(line)
    if n == 1:
        return True, "torch=1 on the line"
    return False, f"the line has {'torch=%d' % n if n else 'no torch='} (the flashlight is torch=1)"


def child(node, name):
    return next((c for c in node.children if c.name == name), None)


def donor_flash(donor):
    """the donor's /product/camera flash property (not a placeholder), or None"""
    root, _ = adt.parse(donor)
    product = child(root, "product")
    camera = child(product, "camera") if product is not None else None
    if camera is None:
        return None
    return next(((k, 0, v) for k, f, v in camera.props if k == "flash" and not f), None)


def add_flash(root, prop):
    product = child(root, "product")
    if product is None:
        raise SystemExit("adt-camera-flash: the tree has no /product")
    camera = child(product, "camera")
    if camera is None:
        camera = adt.Node()
        camera.props = [("name", 0, b"camera\0")]
        product.children.append(camera)
    camera.props = [p for p in camera.props if p[0] != "flash"] + [prop]


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("inp")
    ap.add_argument("out")
    ap.add_argument("--donor", required=True)
    ap.add_argument("--when", choices=("auto", "yes", "no"), default="auto")
    ap.add_argument("--line")
    ap.add_argument("--kernel")
    args = ap.parse_args(argv)
    data = Path(args.inp).read_bytes()
    add, why = wanted(args)
    prop = donor_flash(adt.load(args.donor)) if add else None
    if not add or prop is None:
        Path(args.out).write_bytes(data)
        if add:
            why = f"{why}, but the donor {args.donor} has no /product/camera flash"
        print(f"adt-camera-flash: no /product/camera flash: {why} (Control Centre offers no flashlight)")
        return 0
    root, _ = adt.parse(data)
    add_flash(root, prop)
    Path(args.out).write_bytes(adt.serialize(root))
    print(f"adt-camera-flash: /product/camera flash from the donor ({prop[2].hex()}): {why}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
