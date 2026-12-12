#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""adt-camera-flash.py on made-up trees (no Apple file): the donor's /product/camera flash copied as it is (a placeholder
never), into a /product/camera made for it or one already there (its other properties kept); added only with torch=1 on
the line (or --when yes); without it, or with a donor that has none, the tree is byte for byte as it was; a second run
replaces, never doubles, the property."""
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "herolte"))
import adt  # noqa: E402

TOOL = HERE / "adt-camera-flash.py"
fails = 0


def node(name, props=(), children=(), flagged=()):
    n = adt.Node()
    n.props = [("name", 0, name.encode() + b"\0")] + [(k, 0, v) for k, v in props] + [(k, 1, v) for k, v in flagged]
    n.children = list(children)
    return n


def check(cond, what):
    global fails
    if not cond:
        fails += 1
        print("FAIL", what)


def run(*args):
    r = subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True)
    check(r.returncode == 0, f"{args}: exit {r.returncode} {r.stderr}")
    return r.stdout


def cameras(path):
    root, _ = adt.parse(Path(path).read_bytes())
    product = next(c for c in root.children if c.name == "product")
    return [c for c in product.children if c.name == "camera"]


with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    base = node("device-tree", children=[node("product", [("product-name", b"x\0")]), node("arm-io")])
    (d / "base.adt").write_bytes(adt.serialize(base))
    withcam = node("device-tree", children=[node("product", children=[node("camera", [("other", b"\x09\0\0\0")])])])
    (d / "withcam.adt").write_bytes(adt.serialize(withcam))
    donor = node("device-tree", children=[node("product", children=[node("camera", [("flash", b"\x01\0\0\0"),
                                                                                     ("lens", b"\x02\0\0\0")])])])
    (d / "donor.adt").write_bytes(adt.serialize(donor))
    ph = node("device-tree", children=[node("product", children=[node("camera", flagged=[("flash", b"\0\0\0\0")])])])
    (d / "placeholder.adt").write_bytes(adt.serialize(ph))

    for line, want in (("torch=1", True), ("a torch=1 b", True), ("torch=0", False), ("", False), ("torch=2", False),
                       ("torch=1x", False), ("notorch=1", False)):
        out = d / "out.adt"
        run(d / "base.adt", out, "--donor", d / "donor.adt", "--line", line)
        cams = cameras(out)
        check(bool(cams) == want, f"line {line!r}: camera {bool(cams)}, want {want}")
        if want:
            props = {k: (f, v) for k, f, v in cams[0].props}
            check(set(props) == {"name", "flash"}, f"line {line!r}: properties {sorted(props)} (only flash taken)")
            check(props["flash"] == (0, b"\x01\0\0\0"), "the value not copied as it is")
        else:
            check(out.read_bytes() == (d / "base.adt").read_bytes(), f"line {line!r}: the tree changed")
    out = d / "out.adt"
    run(d / "withcam.adt", out, "--donor", d / "donor.adt", "--when", "yes")
    cams = cameras(out)
    check(len(cams) == 1 and {k for k, _, _ in cams[0].props} == {"name", "other", "flash"}, "an existing camera node")
    run(out, d / "twice.adt", "--donor", d / "donor.adt", "--when", "yes")
    check(sum(k == "flash" for k, _, _ in cameras(d / "twice.adt")[0].props) == 1, "a second run doubled flash")
    for bad in ("placeholder.adt", "base.adt"):
        run(d / "base.adt", out, "--donor", d / bad, "--when", "yes")
        check(out.read_bytes() == (d / "base.adt").read_bytes(), f"donor {bad} changed the tree")
    run(d / "base.adt", out, "--donor", d / "donor.adt", "--when", "no", "--line", "torch=1")
    check(not cameras(out), "--when no added it")

print(f"adt-camera-flash-test: {'ok' if not fails else f'{fails} failed'}")
sys.exit(1 if fails else 0)
