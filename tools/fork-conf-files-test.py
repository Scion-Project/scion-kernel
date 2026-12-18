#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/fork-conf-files.py: the build attribute of a fork_copy line put into a synthetic tree's conf/files, once; a line
the fork lists refused; --again idempotent. Then copies of the tool each with one rule broken on purpose: every one must
fail this test. No network; temporary directories only."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOL = HERE / "fork-conf-files.py"

FORK_FILES = "# the fork's list\nbsd/dev/hakios.ssp.c\toptional scion_generic_arm64\nbsd/dev/hakios.old.c\tstandard\n"
LIST = """# a fork_copy list
drivers/a/hakios.ssp.c bsd/dev/hakios.ssp.c
drivers/a/hakios.x.h bsd/dev/hakios.x.h
drivers/a/hakios.x_link.c bsd/dev/hakios.x_link.c optional scion_generic_arm64
drivers/a/hakios.x_fmt.c bsd/dev/hakios.x_fmt.c optional scion_generic_arm64
drivers/b/Thing.cpp iokit/Kernel/arm/Thing.cpp optional scion_frankel
"""


def run(tool, root, *args):
    p = subprocess.run([sys.executable, str(tool), *args], cwd=root, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def tree(root, files=FORK_FILES):
    for d in ("bsd", "iokit"):
        (root / "t" / d / "conf").mkdir(parents=True, exist_ok=True)
    (root / "t/bsd/conf/files").write_text(files)
    (root / "t/iokit/conf/files").write_text("iokit/Kernel/IOLib.cpp\tstandard\n")
    return root / "t"


def check(tool):
    """the failures of one copy of the tool"""
    failed = []

    def expect(what, ok):
        if not ok:
            failed.append(what)

    with tempfile.TemporaryDirectory() as d:
        root = Path(d)
        (root / "list").write_text(LIST)
        t = tree(root)
        rc, out = run(tool, root, "list", str(t))
        bsd = (t / "bsd/conf/files").read_text()
        iok = (t / "iokit/conf/files").read_text()
        expect("first run succeeds", rc == 0)
        expect("the fork's lines are kept as they were", bsd.startswith(FORK_FILES))
        expect("two bsd lines appended, tab-separated, in order",
               bsd[len(FORK_FILES):] == "bsd/dev/hakios.x_link.c\toptional scion_generic_arm64\n"
                                        "bsd/dev/hakios.x_fmt.c\toptional scion_generic_arm64\n")
        expect("the .cpp line goes to iokit/conf/files",
               iok == "iokit/Kernel/IOLib.cpp\tstandard\niokit/Kernel/arm/Thing.cpp\toptional scion_frankel\n")
        expect("a header or two-field line adds nothing", "hakios.x.h" not in bsd and bsd.count("hakios.ssp.c") == 1)

        # the fork's tree, a second time without --again: the lines are there now, as if the fork listed them
        rc, out = run(tool, root, "list", str(t))
        expect("a target already listed is refused on a fresh tree", rc == 1 and "lists it already" in out)
        expect("a refusal writes nothing", (t / "bsd/conf/files").read_text() == bsd)

        rc, out = run(tool, root, "list", str(t), "--again")
        expect("--again on a complete tree succeeds and adds nothing",
               rc == 0 and (t / "bsd/conf/files").read_text() == bsd and (t / "iokit/conf/files").read_text() == iok)

        # --again with one line missing (a file added to the list since the tree was made)
        (t / "bsd/conf/files").write_text(bsd.replace("bsd/dev/hakios.x_fmt.c\toptional scion_generic_arm64\n", ""))
        rc, out = run(tool, root, "list", str(t), "--again")
        expect("--again appends a missing line once", rc == 0 and (t / "bsd/conf/files").read_text() == bsd)

        # --again with another attribute
        (root / "list2").write_text(LIST.replace("x_link.c optional scion_generic_arm64", "x_link.c optional scion_frankel"))
        rc, out = run(tool, root, "list2", str(t), "--again")
        expect("--again refuses a changed attribute", rc == 1 and "FRESH=1" in out)
        expect("... and writes nothing", (t / "bsd/conf/files").read_text() == bsd)

        # a target the fork lists by hand, with an attribute in the list
        t = tree(root)
        (root / "list3").write_text(LIST + "drivers/a/hakios.old.c bsd/dev/hakios.old.c optional scion_generic_arm64\n")
        rc, out = run(tool, root, "list3", str(t))
        expect("a target the fork lists is refused", rc == 1 and "hakios.old.c" in out)
        expect("... and nothing of the list is written", (t / "bsd/conf/files").read_text() == FORK_FILES)

        # malformed lists
        for name, text, why in [
            ("header", "drivers/a/x.h bsd/dev/x.h optional scion_generic_arm64\n", "an attribute on a header"),
            ("attr", "drivers/a/x.c bsd/dev/x.c optional scion-generic\n", "an attribute with a dash"),
            ("twice", "a/x.c bsd/dev/x.c optional a\nb/x.c bsd/dev/x.c optional a\n", "one target twice"),
            ("nodir", "a/x.c net/x.c optional a\n", "a tree directory with no conf/files"),
            ("one", "drivers/a/x.c\n", "a line of one field"),
        ]:
            t = tree(root)
            (root / name).write_text(text)
            rc, out = run(tool, root, name, str(t))
            expect(f"refused: {why}", rc == 1 and (t / "bsd/conf/files").read_text() == FORK_FILES)
        rc, out = run(tool, root, "list")
        expect("refused: no tree argument", rc == 1)
    return failed


MUTANTS = [
    ("the fork's line not refused", "            if not again:\n", "            if False:\n"),
    ("--again does not compare the attribute", "            elif have[target] != attribute:", "            elif False:"),
    ("a space, not a tab", 'f"{target}\\t{attribute}\\n"', 'f"{target} {attribute}\\n"'),
    ("an attribute on a header taken", 'if not target.endswith(".c") and not target.endswith(".cpp"):', "if False:"),
    ("a refusal still writes", "    if errors:\n        for e in errors:", "    if False:\n        for e in errors:"),
    ("always bsd/conf/files", 'target.split("/", 1)[0] / "conf"', '"bsd" / "conf"'),
    ("a target twice taken", "        if target in seen:", "        if False:"),
    ("a dash taken in an attribute", 'r"^[A-Za-z0-9_]+( [A-Za-z0-9_]+)*$"', 'r"^.+$"'),
]

failed = check(TOOL)
for f in failed:
    print(f"fork-conf-files-test: FAILED: {f}")
if failed:
    sys.exit(1)
src = TOOL.read_text()
with tempfile.TemporaryDirectory() as d:
    for i, (why, old, new) in enumerate(MUTANTS, 1):
        if src.count(old) != 1:
            print(f"fork-conf-files-test: wrong copy {i} ({why}): its text is not in the tool once")
            sys.exit(1)
        m = Path(d) / f"m{i}.py"
        m.write_text(src.replace(old, new))
        if not check(m):
            print(f"fork-conf-files-test: wrong copy {i} ({why}): NOT CAUGHT")
            sys.exit(1)
        print(f"fork-conf-files-test: wrong copy {i} ({why}): caught")
print(f"fork-conf-files-test: ok ({len(MUTANTS)} wrong copies caught)")
