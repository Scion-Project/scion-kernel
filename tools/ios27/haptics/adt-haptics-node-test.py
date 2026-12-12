#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""adt-haptics-node.py on made-up trees (no Apple file): the donor's /product/haptics copied as it is, placeholders,
name and phandle left out; added only with haptics=1 or 2 on the line (or --when yes); a donor without the node, or a
line without the argument, leaves the tree byte for byte as it was; a second run replaces, never doubles, the node."""
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "herolte"))
import adt  # noqa: E402

TOOL = HERE / "adt-haptics-node.py"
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


def haptics_of(path):
    root, _ = adt.parse(Path(path).read_bytes())
    product = next(c for c in root.children if c.name == "product")
    return [c for c in product.children if c.name == "haptics"]


with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    base = node("device-tree", children=[node("product", [("product-name", b"x\0")]), node("arm-io")])
    (d / "base.adt").write_bytes(adt.serialize(base))
    hap = node("haptics", [("AAPL,phandle", b"\x07\0\0\0"), ("closed-loop", b"\x01\0\0\0"), ("made-up", b"\x05\0\0\0")],
               flagged=[("placeholder", b"\0\0\0\0")])
    donor = node("device-tree", children=[node("product", [("product-name", b"y\0")], [hap])])
    (d / "donor.adt").write_bytes(adt.serialize(donor))
    (d / "bare.adt").write_bytes(adt.serialize(node("device-tree", children=[node("product")])))

    for line, want in (("haptics=1", True), ("a=1 haptics=2 b", True), ("haptics=0", False), ("", False),
                       ("haptics=3", False), ("haptics=1x", False), ("nohaptics=1", False)):
        out = d / "out.adt"
        run(d / "base.adt", out, "--donor", d / "donor.adt", "--line", line)
        got = haptics_of(out)
        check(bool(got) == want, f"line {line!r}: node {bool(got)}, want {want}")
        if want:
            props = {k: (f, v) for k, f, v in got[0].props}
            check(set(props) == {"name", "closed-loop", "made-up"}, f"line {line!r}: properties {sorted(props)}")
            check(props["closed-loop"] == (0, b"\x01\0\0\0") and props["made-up"] == (0, b"\x05\0\0\0"),
                  "values not copied as they are")
        else:
            check(out.read_bytes() == (d / "base.adt").read_bytes(), f"line {line!r}: the tree changed")
    out = d / "out.adt"
    run(d / "base.adt", out, "--donor", d / "bare.adt", "--when", "yes")
    check(out.read_bytes() == (d / "base.adt").read_bytes(), "a donor without the node changed the tree")
    run(d / "base.adt", out, "--donor", d / "donor.adt", "--when", "no", "--line", "haptics=1")
    check(not haptics_of(out), "--when no added the node")
    run(d / "base.adt", out, "--donor", d / "donor.adt", "--when", "yes")
    run(out, d / "twice.adt", "--donor", d / "donor.adt", "--when", "yes")
    check(len(haptics_of(d / "twice.adt")) == 1, "a second run doubled the node")
    root, _ = adt.parse((d / "twice.adt").read_bytes())
    check(any(c.name == "arm-io" for c in root.children), "the rest of the tree lost")

print(f"adt-haptics-node-test: {'ok' if not fails else f'{fails} failed'}")
sys.exit(1 if fails else 0)
