#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""The device-tree node by which iOS 27 plays haptics on the "Actuator" device: /product/haptics.

    adt-haptics-node.py IN.adt OUT.adt --donor DONOR.adt [--when auto|yes|no] [--line LINE] [--kernel KERNEL]

Why. MobileGestalt answers DeviceSupportsClosedLoopHaptics from the device tree's /product/haptics (its closed-loop and
supports-3rd-party-haptics properties); with that answer iOS synthesizes vibration and haptic feedback as audio and
plays it on the audio device whose UID is "Actuator" (the S9's: userland/src/audio_plugin.c, which writes it to the
kernel's /dev/hakios-haptic). Without the node it looks in IOKit for an old-style vibrator, which nothing here is, and
does not vibrate (docs/ru/notes.md, the iOS 16.5 loader's note on the same node). The S9's iOS 27 tree
(tools/ios27/mkadt_starlte.py) takes /product's properties from the donor tree (the real N104AP one) but not its child
nodes, so it has no /product/haptics.

What. The donor's own /product/haptics, copied as it is (its properties, placeholders and phandle left out): nothing
here invents its values, and the donor is the owner's file, never in git. A donor without the node leaves the tree
unchanged (and says so).

When (--when auto, make-boot-image.sh's): only if the boot image's command line, with the kernel's built-in arguments it
does not name (tools/ios27/s9/cmdline-inject.py's model), has haptics=1 or haptics=2, so the kernel makes
/dev/hakios-haptic (bsd/dev/starlte_haptic.c); otherwise OUT is IN unchanged. --when yes adds it regardless, --when no
never. MobileGestalt may keep an earlier answer in its cache on /var: remove the cache for the answer to be made again.

Unverified until a phone run: that iOS 27's MobileGestalt still reads this node, and what else the haptic server
(com.apple.audio.hapticd in audiomxd) waits for (AHSFirmwareReadyNotifier in the IOKit registry: the fork's kernel
publishes one with haptics=; docs/ios27/HAPTICS.md).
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


def haptics(line):
    """the value of haptics= on the line (the first, as the kernel's PE_parse_boot_argn takes it); 0 if none"""
    for tok in (line or "").replace("\t", " ").split(" "):
        if tok.startswith("haptics="):
            m = re.fullmatch(r"haptics=(0x[0-9a-fA-F]+|\d+)", tok)
            return int(m.group(1), 0) if m else 0
    return 0


def wanted(args):
    """(add the node?, why)"""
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
    n = haptics(line)
    if n in (1, 2):
        return True, f"haptics={n} on the line"
    return False, f"the line has {'haptics=%d' % n if n else 'no haptics='} (the motor is haptics=1, a dry run 2)"


def child(node, name):
    return next((c for c in node.children if c.name == name), None)


def donor_haptics(donor):
    """the donor's /product/haptics properties (no placeholders, no name or phandle), or None"""
    root, _ = adt.parse(donor)
    product = child(root, "product")
    node = child(product, "haptics") if product is not None else None
    if node is None:
        return None
    return [(k, 0, v) for k, f, v in node.props if not f and k not in ("name", "AAPL,phandle")]


def add_node(root, props):
    product = child(root, "product")
    if product is None:
        raise SystemExit("adt-haptics-node: the tree has no /product")
    product.children = [c for c in product.children if c.name != "haptics"]
    node = adt.Node()
    node.props = [("name", 0, b"haptics\0")] + props
    product.children.append(node)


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
    props = donor_haptics(adt.load(args.donor)) if add else None
    if not add or props is None:
        Path(args.out).write_bytes(data)
        if add:
            why = f"{why}, but the donor {args.donor} has no /product/haptics"
        print(f"adt-haptics-node: no /product/haptics: {why} (iOS does not play haptics)")
        return 0
    root, _ = adt.parse(data)
    add_node(root, props)
    Path(args.out).write_bytes(adt.serialize(root))
    print(f"adt-haptics-node: /product/haptics from the donor ({', '.join(k for k, _, _ in props) or 'no properties'}): {why}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
